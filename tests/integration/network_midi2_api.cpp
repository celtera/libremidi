// Network MIDI 2.0 through midi_in / midi_out, over the loopback interface.

#include "../include_catch.hpp"

#include <libremidi/backends/net/midi2_udp.hpp>
#include <libremidi/configurations.hpp>
#include <libremidi/libremidi.hpp>
#include <libremidi/protocols/network_midi2.hpp>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <span>
#include <string_view>
#include <thread>
#include <vector>

namespace nm2 = libremidi::network_midi2;

namespace
{
using namespace std::chrono_literals;

// A port that is free right now, as the system says: several of these tests
// can run at the same time.
int free_port()
{
  namespace asio = boost::asio;
  asio::io_context ctx;
  asio::ip::udp::socket socket{
      ctx, asio::ip::udp::endpoint{asio::ip::make_address("127.0.0.1"), 0}};
  return socket.local_endpoint().port();
}

struct received
{
  std::mutex mutex;
  std::vector<uint32_t> words;

  auto callback()
  {
    return [this](const libremidi::ump& m) {
      std::lock_guard lock{mutex};
      words.insert(words.end(), m.data, m.data + m.size());
    };
  }

  // As it came: SysEx kept, MIDI 1 channel messages left as they are
  libremidi::ump_input_configuration configuration()
  {
    libremidi::ump_input_configuration c;
    c.on_message = callback();
    c.ignore_sysex = false;
    c.midi1_channel_events_to_midi2 = false;
    return c;
  }

  std::vector<uint32_t> wait_for(std::size_t count, std::chrono::milliseconds timeout = 3000ms)
  {
    const auto end = std::chrono::steady_clock::now() + timeout;
    for (;;)
    {
      {
        std::lock_guard lock{mutex};
        if (words.size() >= count || std::chrono::steady_clock::now() > end)
          return words;
      }
      std::this_thread::sleep_for(5ms);
    }
  }
};

libremidi::net_ump::dgram_input_configuration input(int port)
{
  libremidi::net_ump::dgram_input_configuration c;
  c.client_name = "libremidi test input";
  c.protocol = libremidi::net_ump::protocol::MIDI2_UDP;
  c.accept = "127.0.0.1";
  c.host = "127.0.0.1";
  c.port = port;
  return c;
}

libremidi::net_ump::dgram_output_configuration output(int port)
{
  libremidi::net_ump::dgram_output_configuration c;
  c.client_name = "libremidi test output";
  c.protocol = libremidi::net_ump::protocol::MIDI2_UDP;
  c.host = "127.0.0.1";
  c.port = port;
  return c;
}

// There is nothing to enumerate: the address is in the configuration,
// the port only has to name the right API.
template <typename Port>
Port port_of(const auto& midi)
{
  Port p;
  p.api = midi.get_current_api();
  return p;
}

// A bare socket that says to a host what a session of ours would not
struct peer
{
  using udp = boost::asio::ip::udp;
  boost::asio::io_context ctx;
  udp::socket socket{ctx, udp::endpoint{boost::asio::ip::make_address("127.0.0.1"), 0}};
  udp::endpoint host;

  explicit peer(int port)
      : host{boost::asio::ip::make_address("127.0.0.1"), static_cast<unsigned short>(port)}
  {
    socket.non_blocking(true);
  }

  void send(const nm2::datagram_writer& w)
  {
    boost::system::error_code ec;
    socket.send_to(boost::asio::buffer(w.bytes), host, 0, ec);
  }

  void invite()
  {
    nm2::datagram_writer w;
    w.identity(nm2::command::invitation, 0, "somebody", "somebody");
    send(w);
  }

  // The next datagram, or nothing
  std::vector<uint8_t> receive(std::chrono::milliseconds timeout = 0ms)
  {
    const auto end = std::chrono::steady_clock::now() + timeout;
    for (;;)
    {
      std::vector<uint8_t> data(2000);
      udp::endpoint from;
      boost::system::error_code ec;
      data.resize(socket.receive_from(boost::asio::buffer(data), from, 0, ec));
      if (!ec || std::chrono::steady_clock::now() >= end)
        return data;
      std::this_thread::sleep_for(1ms);
    }
  }

  // The next datagram that starts with this command, or nothing
  std::vector<uint8_t>
  wait_for_command(nm2::command code, std::chrono::milliseconds timeout = 2000ms)
  {
    const auto end = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < end)
      if (auto data = receive(10ms); data.size() > 4 && data[4] == static_cast<uint8_t>(code))
        return data;
    return {};
  }

  // Answers the Ping of the host, as somebody who really is at this address can
  bool answer_ping()
  {
    const auto data = wait_for_command(nm2::command::ping);
    if (data.size() < 12)
      return false;
    nm2::datagram_writer w;
    w.begin(nm2::command::ping_reply, 1);
    w.raw(std::span{data}.subspan(8, 4));
    send(w);
    return true;
  }
};

const std::vector<uint32_t> some_ump{
    0x40903C00, 0xFFFF0000,            // MIDI 2 note on
    0x20B00740,                        // MIDI 1 control change
    0x30160102, 0x03040506,            // SysEx7, start
    0x30330708, 0x09000000,            // SysEx7, end
    0x40803C00, 0x00000000,            // MIDI 2 note off
};
}

TEST_CASE("an output that invites an input that hosts", "[network_midi2][api]")
{
  const int port = free_port();
  received r;
  libremidi::midi_in in{r.configuration(), input(port)};
  REQUIRE(in.open_virtual_port("host") == stdx::error{});

  libremidi::midi_out out{{}, output(port)};
  REQUIRE(out.open_port(port_of<libremidi::output_port>(out), "client") == stdx::error{});

  // open_port has waited for the session: this goes through at once
  REQUIRE(out.send_ump(some_ump.data(), some_ump.size()) == stdx::error{});
  CHECK(r.wait_for(some_ump.size()) == some_ump);

  // One packet at a time as well
  REQUIRE(out.send_ump(0x40903D00u, 0x12340000u) == stdx::error{});
  CHECK(r.wait_for(some_ump.size() + 2).size() == some_ump.size() + 2);

  CHECK(out.close_port() == stdx::error{});
  CHECK(in.close_port() == stdx::error{});
}

TEST_CASE("an input that invites an output that hosts", "[network_midi2][api]")
{
  const int port = free_port();
  libremidi::midi_out out{{}, output(port)};
  REQUIRE(out.open_virtual_port("host") == stdx::error{});

  // Nobody is there yet
  CHECK(out.send_ump(some_ump.data(), some_ump.size()) != stdx::error{});

  received r;
  libremidi::midi_in in{r.configuration(), input(port)};
  REQUIRE(in.open_port(port_of<libremidi::input_port>(in), "client") == stdx::error{});

  // The input does not wait for the host: try until the session is there
  bool sent = false;
  for (int i = 0; i < 400 && !sent; i++)
  {
    sent = out.send_ump(some_ump.data(), some_ump.size()) == stdx::error{};
    if (!sent)
      std::this_thread::sleep_for(5ms);
  }
  REQUIRE(sent);
  CHECK(r.wait_for(some_ump.size()) == some_ump);
}

TEST_CASE("a host with a secret only lets in those who know it", "[network_midi2][api]")
{
  const int port = free_port();
  received r;
  auto in_conf = input(port);
  in_conf.shared_secret = "open sesame";
  libremidi::midi_in in{r.configuration(), in_conf};
  REQUIRE(in.open_virtual_port("host") == stdx::error{});

  SECTION("the right one")
  {
    auto conf = output(port);
    conf.shared_secret = "open sesame";
    libremidi::midi_out out{{}, conf};
    REQUIRE(out.open_port(port_of<libremidi::output_port>(out), "client") == stdx::error{});
    REQUIRE(out.send_ump(some_ump.data(), some_ump.size()) == stdx::error{});
    CHECK(r.wait_for(some_ump.size()) == some_ump);
  }
  SECTION("a wrong one")
  {
    auto conf = output(port);
    conf.shared_secret = "abracadabra";
    conf.connection_timeout_ms = 500;
    libremidi::midi_out out{{}, conf};
    CHECK(out.open_port(port_of<libremidi::output_port>(out), "client") != stdx::error{});
    CHECK(out.send_ump(some_ump.data(), some_ump.size()) != stdx::error{});
    CHECK(r.wait_for(1, 100ms).empty());
  }
  SECTION("none")
  {
    auto conf = output(port);
    conf.connection_timeout_ms = 500;
    libremidi::midi_out out{{}, conf};
    CHECK(out.open_port(port_of<libremidi::output_port>(out), "client") != stdx::error{});
  }
}

TEST_CASE("a host on every interface takes IPv4 and IPv6 clients", "[network_midi2][api]")
{
  const int port = free_port();
  received r;
  auto in_conf = input(port);
  in_conf.accept = "0.0.0.0";
  libremidi::midi_in in{r.configuration(), in_conf};
  REQUIRE(in.open_virtual_port("host") == stdx::error{});

  std::size_t expected = 0;
  for (const char* address : {"127.0.0.1", "::1"})
  {
    auto conf = output(port);
    conf.host = address;
    conf.connection_timeout_ms = 1000;
    libremidi::midi_out out{{}, conf};
    if (out.open_port(port_of<libremidi::output_port>(out), "client") != stdx::error{})
    {
      // Machines without IPv6 exist; none without IPv4 runs these tests
      REQUIRE(std::string_view{address} == "::1");
      WARN("no IPv6 loopback here");
      continue;
    }
    REQUIRE(out.send_ump(some_ump.data(), some_ump.size()) == stdx::error{});
    expected += some_ump.size();
    CHECK(r.wait_for(expected).size() == expected);
  }
}

TEST_CASE("nobody at the other end: the output says so", "[network_midi2][api]")
{
  auto conf = output(free_port());
  conf.connection_timeout_ms = 200;
  libremidi::midi_out out{{}, conf};
  CHECK(out.open_port(port_of<libremidi::output_port>(out), "client") != stdx::error{});
  CHECK(out.send_ump(some_ump.data(), some_ump.size()) != stdx::error{});
}

TEST_CASE("an output finds its host again after the host went away", "[network_midi2][api]")
{
  const int port = free_port();
  libremidi::midi_out out{{}, output(port)};

  {
    received r;
    libremidi::midi_in in{r.configuration(), input(port)};
    REQUIRE(in.open_virtual_port("host") == stdx::error{});
    REQUIRE(out.open_port(port_of<libremidi::output_port>(out), "client") == stdx::error{});
    REQUIRE(out.send_ump(some_ump.data(), some_ump.size()) == stdx::error{});
    CHECK(r.wait_for(some_ump.size()) == some_ump);
  }

  // The host said goodbye: nowhere to send to
  bool refused = false;
  for (int i = 0; i < 200 && !refused; i++)
  {
    refused = out.send_ump(some_ump.data(), some_ump.size()) != stdx::error{};
    if (!refused)
      std::this_thread::sleep_for(5ms);
  }
  REQUIRE(refused);

  // Another one comes up at the same place: the output invites it by itself
  received r;
  libremidi::midi_in in{r.configuration(), input(port)};
  REQUIRE(in.open_virtual_port("host") == stdx::error{});

  bool sent = false;
  for (int i = 0; i < 1500 && !sent; i++)
  {
    sent = out.send_ump(some_ump.data(), some_ump.size()) == stdx::error{};
    if (!sent)
      std::this_thread::sleep_for(10ms);
  }
  REQUIRE(sent);
  CHECK(r.wait_for(some_ump.size()) == some_ump);
}

TEST_CASE("invitations from nowhere do not keep real clients out", "[network_midi2][api]")
{
  const int port = free_port();
  received r;
  libremidi::midi_in in{r.configuration(), input(port)};
  REQUIRE(in.open_virtual_port("host") == stdx::error{});

  // More invitations than a host has room for, each from its own address,
  // none of them ever followed by anything
  namespace asio = boost::asio;
  using udp = asio::ip::udp;
  asio::io_context ctx;
  libremidi::network_midi2::datagram_writer invitation;
  invitation.identity(libremidi::network_midi2::command::invitation, 0, "nobody", "nobody");
  const udp::endpoint host{asio::ip::make_address("127.0.0.1"), static_cast<unsigned short>(port)};
  std::vector<udp::socket> strangers;
  for (int i = 0; i < 40; i++)
  {
    strangers.emplace_back(ctx, udp::endpoint{asio::ip::make_address("127.0.0.1"), 0});
    strangers.back().send_to(asio::buffer(invitation.bytes), host);
  }
  std::this_thread::sleep_for(100ms);

  libremidi::midi_out out{{}, output(port)};
  REQUIRE(out.open_port(port_of<libremidi::output_port>(out), "client") == stdx::error{});
  REQUIRE(out.send_ump(some_ump.data(), some_ump.size()) == stdx::error{});
  CHECK(r.wait_for(some_ump.size()) == some_ump);
}

TEST_CASE("a new port does not give a new series of guesses", "[network_midi2][api]")
{
  libremidi::net_ump::midi2_udp_endpoint host{nullptr, {.shared_secret = "open sesame"}};
  const int port = free_port();
  REQUIRE(host.open_host("127.0.0.1", port) == stdx::error{});

  int looked_at = 0;
  for (int i = 0; i < 10; i++)
  {
    peer p{port};
    p.invite();
    const auto request
        = p.wait_for_command(nm2::command::invitation_reply_authentication_required);
    REQUIRE(!request.empty());
    nm2::datagram_writer wrong;
    wrong.begin(nm2::command::invitation_with_authentication, 8);
    wrong.raw(nm2::sha256::digest{});
    p.send(wrong);
    looked_at += !p.receive(50ms).empty();
  }
  // Half a second of them: the first, and one more on a slow machine
  CHECK(looked_at >= 1);
  CHECK(looked_at <= 2);
}

TEST_CASE(
    "strangers that send more than an invitation do not keep clients out", "[network_midi2][api]")
{
  std::atomic<int> received_words{0};
  libremidi::net_ump::midi2_udp_endpoint host{nullptr, {}};
  host.on_ump = [&](std::span<const uint32_t> w) { received_words += int(w.size()); };
  const int port = free_port();
  REQUIRE(host.open_host("127.0.0.1", port) == stdx::error{});

  // Somebody who is really there, and says nothing
  libremidi::net_ump::midi2_udp_endpoint quiet{nullptr, {}};
  REQUIRE(quiet.open_client("127.0.0.1", port) == stdx::error{});
  REQUIRE(quiet.wait_until_established(2s));
  std::this_thread::sleep_for(300ms);

  std::vector<std::unique_ptr<peer>> strangers;
  for (int i = 0; i < 40; i++)
  {
    auto& p = *strangers.emplace_back(std::make_unique<peer>(port));
    p.invite();
    nm2::datagram_writer w;
    w.ping(nm2::command::ping, 1);
    p.send(w);
  }
  std::this_thread::sleep_for(100ms);

  libremidi::net_ump::midi2_udp_endpoint client{nullptr, {}};
  REQUIRE(client.open_client("127.0.0.1", port) == stdx::error{});
  CHECK(client.wait_until_established(2s));

  // The quiet one has not lost its place: its data still arrives
  REQUIRE(quiet.send_ump(some_ump.data(), some_ump.size()) == stdx::error{});
  for (int i = 0; i < 400 && received_words == 0; i++)
    std::this_thread::sleep_for(5ms);
  CHECK(received_words == int(some_ump.size()));
}

TEST_CASE("a client that found the host full gets in later", "[network_midi2][api]")
{
  libremidi::net_ump::midi2_udp_endpoint host{nullptr, {}};
  const int port = free_port();
  REQUIRE(host.open_host("127.0.0.1", port) == stdx::error{});

  // As many as there is room for, all really there
  std::vector<std::unique_ptr<peer>> others;
  for (std::size_t i = 0; i < host.max_sessions; i++)
  {
    auto& p = *others.emplace_back(std::make_unique<peer>(port));
    p.invite();
    REQUIRE(p.answer_ping());
  }
  std::this_thread::sleep_for(50ms);

  // One more is refused, and what it says to that is not answered again
  peer refused{port};
  refused.invite();
  const auto bye = refused.wait_for_command(nm2::command::bye);
  REQUIRE(bye.size() == 8);
  CHECK(bye[6] == static_cast<uint8_t>(nm2::bye_reason::too_many_sessions));
  nm2::datagram_writer reply;
  reply.simple(nm2::command::bye_reply);
  refused.send(reply);
  CHECK(refused.receive(100ms).empty());

  libremidi::net_ump::midi2_udp_endpoint client{nullptr, {}};
  REQUIRE(client.open_client("127.0.0.1", port) == stdx::error{});
  CHECK_FALSE(client.wait_until_established(1s));
  CHECK(client.refused());

  // Somebody leaves
  nm2::datagram_writer leave;
  leave.bye(nm2::bye_reason::user_terminated);
  others.back()->send(leave);

  for (int i = 0; i < 80 && client.established_sessions() == 0; i++)
    std::this_thread::sleep_for(100ms);
  CHECK(client.established_sessions() == 1);
}

TEST_CASE("a host that is closing does not take new clients", "[network_midi2][api]")
{
  auto host = std::make_unique<libremidi::net_ump::midi2_udp_endpoint>(
      nullptr, nm2::session_configuration{});
  const int port = free_port();
  REQUIRE(host->open_host("127.0.0.1", port) == stdx::error{});

  // Never answers the Bye: the host waits for it a moment
  peer first{port}, second{port};
  first.invite();
  REQUIRE(!first.wait_for_command(nm2::command::invitation_reply_accepted).empty());

  std::thread closing{[&] { host.reset(); }};
  CHECK(!first.wait_for_command(nm2::command::bye).empty());
  second.invite();
  const auto answer = second.receive(1000ms);
  closing.join();

  REQUIRE(answer.size() == 8);
  CHECK(answer[4] == static_cast<uint8_t>(nm2::command::bye));
}

TEST_CASE("two hosts cannot have the same port", "[network_midi2][api]")
{
  const int port = free_port();
  received r;
  libremidi::midi_in first{r.configuration(), input(port)};
  REQUIRE(first.open_virtual_port("host") == stdx::error{});

  libremidi::midi_in second{r.configuration(), input(port)};
  CHECK(second.open_virtual_port("host") != stdx::error{});
}
