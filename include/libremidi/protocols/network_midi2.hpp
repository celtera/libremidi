#pragma once

#include <libremidi/config.hpp>
#include <libremidi/error.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Network MIDI 2.0 (UDP)
// MIDI Association, M2-124-UM "User Datagram Protocol for Universal MIDI Packets", v1.0
//
// This file is the protocol itself, without any I/O: datagrams go in through
// session::on_datagram, come out through session::send_datagram, and time is
// given by the caller. The network backend drives it with sockets and timers;
// it can as well be driven by hand on platforms that have neither.
NAMESPACE_LIBREMIDI::network_midi2
{
// DNS-SD service type under which hosts are advertised
inline constexpr std::string_view dns_sd_service_type = "_midi2._udp";

// Every datagram starts with "MIDI"
inline constexpr std::array<uint8_t, 4> signature{0x4D, 0x49, 0x44, 0x49};

// A UMP Data command carries at most this many 32-bit words
inline constexpr std::size_t max_ump_words_per_command = 64;

// What we put at most in one datagram: fits an Ethernet frame without fragmentation
inline constexpr std::size_t max_datagram_bytes = 1400;

enum class command : uint8_t
{
  invitation = 0x01,
  invitation_with_authentication = 0x02,
  invitation_with_user_authentication = 0x03,
  invitation_reply_accepted = 0x10,
  invitation_reply_pending = 0x11,
  invitation_reply_authentication_required = 0x12,
  invitation_reply_user_authentication_required = 0x13,
  ping = 0x20,
  ping_reply = 0x21,
  retransmit_request = 0x80,
  retransmit_error = 0x81,
  session_reset = 0x82,
  session_reset_reply = 0x83,
  nak = 0x8F,
  bye = 0xF0,
  bye_reply = 0xF1,
  ump_data = 0xFF,
};

enum class bye_reason : uint8_t
{
  unknown = 0x00,
  user_terminated = 0x01,
  power_down = 0x02,
  too_many_missing_packets = 0x03,
  timeout = 0x04,
  session_not_established = 0x05,
  no_pending_session = 0x06,
  protocol_error = 0x07,

  // Host to client
  too_many_sessions = 0x40,
  authentication_without_prior_invitation = 0x41,
  rejected_by_user = 0x42,
  authentication_failed = 0x43,
  username_not_found = 0x44,
  no_matching_authentication_method = 0x45,

  // Client to host
  invitation_canceled = 0x80,
};

enum class nak_reason : uint8_t
{
  other = 0x00,
  command_not_supported = 0x01,
  command_not_expected = 0x02,
  command_malformed = 0x03,
  bad_ping_reply = 0x20,
};

// Capabilities announced in an Invitation
enum invitation_capabilities : uint8_t
{
  supports_authentication = 0x01,
  supports_user_authentication = 0x02,
};

enum class role : uint8_t
{
  // Waits for invitations
  host,
  // Sends the invitation
  client,
};

enum class session_state : uint8_t
{
  // Nothing going on: a host waits here, a client has not invited yet
  idle,
  // Client: invitation sent, no answer yet (or the host answered "pending")
  inviting,
  // Host: asked the client to authenticate
  authenticating,
  // UMP can flow
  established,
  // Bye sent, waiting for its reply
  closing,
  // Over: see session::close_reason()
  closed,
};

/// Number of 32-bit words of the UMP that starts with this word
constexpr std::size_t ump_word_count(uint32_t first_word) noexcept
{
  constexpr uint8_t sizes[16] = {1, 1, 1, 2, 2, 4, 1, 1, 2, 2, 2, 3, 3, 4, 4, 4};
  return sizes[first_word >> 28];
}

/// Sequence numbers are 16 bits and wrap: a is after b when it is less than half a turn ahead
constexpr bool sequence_after(uint16_t a, uint16_t b) noexcept
{
  return a != b && static_cast<uint16_t>(a - b) < 0x8000;
}

/// SHA-256 (FIPS 180-4), for the authentication digests
struct sha256
{
  using digest = std::array<uint8_t, 32>;

  static digest hash(std::span<const uint8_t> data) noexcept
  {
    static constexpr uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
        0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
        0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
        0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
        0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
        0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
        0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
        0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2};
    static constexpr auto rotr
        = [](uint32_t x, int n) constexpr noexcept { return (x >> n) | (x << (32 - n)); };

    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                     0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

    // Message, then 0x80, zeros, and the length in bits on 64 bits
    std::vector<uint8_t> msg(data.begin(), data.end());
    const uint64_t bits = static_cast<uint64_t>(data.size()) * 8;
    msg.push_back(0x80);
    while (msg.size() % 64 != 56)
      msg.push_back(0);
    for (int i = 7; i >= 0; i--)
      msg.push_back(static_cast<uint8_t>(bits >> (8 * i)));

    for (std::size_t block = 0; block < msg.size(); block += 64)
    {
      uint32_t w[64];
      for (int i = 0; i < 16; i++)
      {
        const uint8_t* p = msg.data() + block + 4 * i;
        w[i] = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
      }
      for (int i = 16; i < 64; i++)
      {
        const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
      }

      uint32_t v[8];
      std::copy_n(h, 8, v);
      for (int i = 0; i < 64; i++)
      {
        const uint32_t s1 = rotr(v[4], 6) ^ rotr(v[4], 11) ^ rotr(v[4], 25);
        const uint32_t ch = (v[4] & v[5]) ^ (~v[4] & v[6]);
        const uint32_t t1 = v[7] + s1 + ch + k[i] + w[i];
        const uint32_t s0 = rotr(v[0], 2) ^ rotr(v[0], 13) ^ rotr(v[0], 22);
        const uint32_t maj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
        const uint32_t t2 = s0 + maj;
        v[7] = v[6];
        v[6] = v[5];
        v[5] = v[4];
        v[4] = v[3] + t1;
        v[3] = v[2];
        v[2] = v[1];
        v[1] = v[0];
        v[0] = t1 + t2;
      }
      for (int i = 0; i < 8; i++)
        h[i] += v[i];
    }

    digest out;
    for (int i = 0; i < 8; i++)
      for (int j = 0; j < 4; j++)
        out[4 * i + j] = static_cast<uint8_t>(h[i] >> (24 - 8 * j));
    return out;
  }

  /// SHA-256 of a nonce followed by text: what a client answers to an authentication request
  static digest hash(std::span<const uint8_t> nonce, std::string_view secret) noexcept
  {
    std::vector<uint8_t> data(nonce.begin(), nonce.end());
    data.insert(data.end(), secret.begin(), secret.end());
    return hash(data);
  }
};

/// One command of a datagram, pointing into it
struct command_view
{
  command code{};
  uint8_t specific_1{};
  uint8_t specific_2{};
  // Always a multiple of four bytes
  std::span<const uint8_t> payload;
  // The four header bytes, as a NAK has to quote them
  std::array<uint8_t, 4> header{};

  uint16_t specific_16() const noexcept { return static_cast<uint16_t>((specific_1 << 8) | specific_2); }
};

/// Goes through the commands of a datagram
struct datagram_reader
{
  std::span<const uint8_t> data;
  std::size_t offset = signature.size();

  explicit datagram_reader(std::span<const uint8_t> datagram) noexcept
      : data{datagram}
  {
  }

  /// False for anything that is not Network MIDI 2.0
  bool valid() const noexcept
  {
    return data.size() >= signature.size()
           && std::equal(signature.begin(), signature.end(), data.begin());
  }

  /// The next command; false at the end, or when what remains is cut short
  bool next(command_view& out) noexcept
  {
    if (offset + 4 > data.size())
      return false;
    const std::size_t payload_bytes = std::size_t{data[offset + 1]} * 4;
    if (offset + 4 + payload_bytes > data.size())
      return false;

    out.code = static_cast<command>(data[offset]);
    out.specific_1 = data[offset + 2];
    out.specific_2 = data[offset + 3];
    out.payload = data.subspan(offset + 4, payload_bytes);
    std::copy_n(data.begin() + offset, 4, out.header.begin());
    offset += 4 + payload_bytes;
    return true;
  }
};

/// Builds a datagram command by command
struct datagram_writer
{
  std::vector<uint8_t> bytes{signature.begin(), signature.end()};

  bool empty() const noexcept { return bytes.size() == signature.size(); }
  std::size_t size() const noexcept { return bytes.size(); }

  /// Starts a command; the payload is then appended with the functions below
  /// and has to add up to payload_words * 4 bytes.
  void begin(command code, std::size_t payload_words, uint8_t specific_1 = 0, uint8_t specific_2 = 0)
  {
    bytes.push_back(static_cast<uint8_t>(code));
    bytes.push_back(static_cast<uint8_t>(payload_words));
    bytes.push_back(specific_1);
    bytes.push_back(specific_2);
  }

  void word(uint32_t w)
  {
    bytes.push_back(static_cast<uint8_t>(w >> 24));
    bytes.push_back(static_cast<uint8_t>(w >> 16));
    bytes.push_back(static_cast<uint8_t>(w >> 8));
    bytes.push_back(static_cast<uint8_t>(w));
  }

  void raw(std::span<const uint8_t> data) { bytes.insert(bytes.end(), data.begin(), data.end()); }

  /// Text, ended by at least one zero and padded with zeros to a multiple of
  /// four bytes. Other implementations read these fields as C strings: without
  /// a zero, a name of exactly 4, 8, 12... bytes runs into the next field for them.
  void text(std::string_view s)
  {
    bytes.insert(bytes.end(), s.begin(), s.end());
    std::size_t i = s.size();
    do
      bytes.push_back(0);
    while (++i % 4 != 0);
  }

  static constexpr std::size_t text_words(std::string_view s) noexcept { return s.size() / 4 + 1; }

  /// The commands that carry a UMP Endpoint name and a Product Instance Id,
  /// optionally after a nonce
  void identity(
      command code, uint8_t specific_2, std::string_view name, std::string_view product_instance_id,
      std::span<const uint8_t> nonce = {})
  {
    begin(
        code, nonce.size() / 4 + text_words(name) + text_words(product_instance_id),
        static_cast<uint8_t>(text_words(name)), specific_2);
    raw(nonce);
    text(name);
    text(product_instance_id);
  }

  void ump_data(uint16_t sequence, std::span<const uint32_t> words)
  {
    begin(
        command::ump_data, words.size(), static_cast<uint8_t>(sequence >> 8),
        static_cast<uint8_t>(sequence));
    for (uint32_t w : words)
      word(w);
  }

  void ping(command code, uint32_t id)
  {
    begin(code, 1);
    word(id);
  }

  void retransmit_request(uint16_t sequence, uint16_t count)
  {
    begin(
        command::retransmit_request, 1, static_cast<uint8_t>(sequence >> 8),
        static_cast<uint8_t>(sequence));
    word(uint32_t{count} << 16);
  }

  /// reason: 0 unknown, 1 the data is not in the retransmit buffer anymore.
  /// first_available: the oldest sequence number that can still be asked for.
  void retransmit_error(uint8_t reason, uint16_t first_available)
  {
    begin(command::retransmit_error, 1, reason, 0);
    word(uint32_t{first_available} << 16);
  }

  void nak(nak_reason reason, const std::array<uint8_t, 4>& refused_header)
  {
    begin(command::nak, 1, static_cast<uint8_t>(reason), 0);
    raw(refused_header);
  }

  void bye(bye_reason reason) { begin(command::bye, 0, static_cast<uint8_t>(reason), 0); }

  void simple(command code) { begin(code, 0); }
};

/// The limits of the name fields
inline constexpr std::size_t max_endpoint_name_bytes = 98;
inline constexpr std::size_t max_product_instance_id_bytes = 42;

/// Wrong answers to authentication requests. Each makes the next attempt wait
/// longer, and a new invitation does not change that: guessing has to be slow.
struct authentication_failures
{
  int count = 0;
  // Attempts are not looked at before this
  uint64_t blocked_until = 0;

  // Without failures for this long, it starts again from nothing
  static constexpr uint64_t forget_after_ms = 60000;
  bool over(uint64_t now) const noexcept
  {
    return count == 0 || now >= blocked_until + forget_after_ms;
  }

  void add(uint64_t now) noexcept
  {
    if (over(now))
      count = 0;
    count++;
    blocked_until = now + (uint64_t{500} << std::min(count - 1, 4));
  }
};

struct session_configuration
{
  // UMP Endpoint name, UTF-8, at most 98 bytes
  std::string endpoint_name = "libremidi";

  // Product Instance Id, ASCII, at most 42 bytes
  std::string product_instance_id = "libremidi";

  // Host: when set, clients have to prove they know it.
  // Client: used when the host asks for authentication.
  std::string shared_secret;

  // How many of the previous UMP Data commands are repeated in each datagram,
  // so that a lost datagram costs nothing as long as the next one arrives.
  int forward_error_correction = 2;

  // How many sent UMP Data commands are kept to answer retransmit requests.
  // A long SysEx goes at a command per millisecond and some receivers ask a
  // few hundred milliseconds late (macOS: 320 ms seen): this is about a second
  // of it, and at most 260 kB per session.
  std::size_t retransmit_buffer_commands = 1024;

  // All in milliseconds
  uint32_t invitation_retry = 1000;
  // Client: gives up on a host that does not answer at all.
  // Host: gives up on a client that does not answer the authentication request.
  uint32_t invitation_timeout = 10000;
  // A Ping is sent when nothing was received for this long
  uint32_t ping_interval = 10000;
  // The session is over when nothing was received for this long
  uint32_t timeout = 30000;
  // How long a missing command is waited for before asking for it. Each
  // repeated request waits twice as long as the one before, up to 16 times
  // recovery_wait, and the command is given up on when the last one has had its
  // time: at 10, 30, 70 and 150 ms, then 310 ms with these values, which leaves
  // room for a retry on a network with a round trip of 100 ms and more.
  uint32_t recovery_wait = 10;
  int retransmit_attempts = 4;
  // Empty UMP Data commands follow the last data, so that the receiver can
  // notice that the last datagrams were lost: it only asks for what it knows
  // to be missing. The first after idle_first, then as many as there are
  // repeats idle_repeat apart, which gives every command its repeats; then,
  // up to idle_commands in all, at idle_first again and twice as long each
  // time, to outlast a burst of loss.
  uint32_t idle_first = 250;
  uint32_t idle_repeat = 10;
  int idle_commands = 6;
};

/// One Network MIDI 2.0 session with one peer.
///
/// Not thread-safe: call everything from one thread, or under one lock.
class session
{
public:
  /// Sends a datagram to the peer
  std::function<void(std::span<const uint8_t>)> send_datagram;

  /// Complete UMPs received from the peer, in order, each exactly once
  std::function<void(std::span<const uint32_t>)> on_ump;

  /// The state changed
  std::function<void(session_state)> on_state;

  session(role r, session_configuration conf)
      : configuration{std::move(conf)}
      , m_role{r}
  {
    configuration.endpoint_name.resize(
        std::min(configuration.endpoint_name.size(), max_endpoint_name_bytes));
    configuration.product_instance_id.resize(
        std::min(configuration.product_instance_id.size(), max_product_instance_id_bytes));
  }

  session_configuration configuration;

  /// Host: can be shared between the sessions with one address, as a client is
  /// free to change its port.
  std::shared_ptr<authentication_failures> failures = std::make_shared<authentication_failures>();

  role get_role() const noexcept { return m_role; }
  session_state state() const noexcept { return m_state; }
  bool established() const noexcept { return m_state == session_state::established; }

  /// Why the session closed, once state() is closed
  bye_reason close_reason() const noexcept { return m_close_reason; }
  /// Whether the peer closed it
  bool closed_by_peer() const noexcept { return m_closed_by_peer; }

  /// When the last datagram of the peer arrived
  uint64_t last_received() const noexcept { return m_last_received; }
  /// Host: whether the peer has shown that it receives what we send to its
  /// address, by answering a Ping or knowing the secret. Anything else can be
  /// sent by anybody, with any source address.
  bool confirmed() const noexcept { return m_confirmed; }

  const std::string& remote_endpoint_name() const noexcept { return m_remote_name; }
  const std::string& remote_product_instance_id() const noexcept { return m_remote_piid; }

  /// Client: starts inviting the host. Call tick() regularly afterwards.
  void invite(uint64_t now)
  {
    if (m_role != role::client)
      return;
    reset_streams();
    m_invite_started = now;
    m_last_received = now;
    m_invitation_pending = false;
    set_state(session_state::inviting);
    send_invitation(now);
  }

  /// Ends the session, telling the peer. The state goes to closed when the
  /// peer acknowledges, or after a few attempts.
  void close(uint64_t now, bye_reason reason = bye_reason::user_terminated)
  {
    switch (m_state)
    {
      case session_state::idle:
      case session_state::closed:
        finish(reason, false);
        return;
      case session_state::closing:
        return;
      default:
        break;
    }
    if (m_state == session_state::inviting)
      reason = bye_reason::invitation_canceled;
    m_close_reason = reason;
    m_bye_attempts = 1;
    m_bye_sent = now;
    set_state(session_state::closing);
    send_bye(reason);
  }

  /// Sends whole UMPs. Fails when the session is not established, or when
  /// the words do not end on a UMP boundary.
  /// While both sides start their streams again the words wait for the peer to
  /// be ready, and this fails when too many are waiting.
  stdx::error send_ump(const uint32_t* words, std::size_t count, uint64_t now)
  {
    if (m_state != session_state::established)
      return std::errc::not_connected;

    // Check before sending anything
    for (std::size_t i = 0; i < count;)
    {
      const std::size_t n = ump_word_count(words[i]);
      if (i + n > count)
        return std::errc::bad_message;
      i += n;
    }

    if (m_reset_pending)
    {
      if (count > max_waiting_words - m_waiting.size())
        return std::errc::no_buffer_space;
      m_waiting.insert(m_waiting.end(), words, words + count);
      return stdx::error{};
    }

    for (std::size_t i = 0; i < count;)
    {
      // As many whole UMPs as a command takes
      std::size_t end = i;
      while (end < count)
      {
        const std::size_t n = ump_word_count(words[end]);
        if (end + n - i > max_ump_words_per_command)
          break;
        end += n;
      }
      send_data_command(std::span<const uint32_t>(words + i, end - i), now);
      i = end;
    }
    return stdx::error{};
  }

  /// A datagram arrived from the peer
  void on_datagram(std::span<const uint8_t> datagram, uint64_t now)
  {
    datagram_reader reader{datagram};
    if (!reader.valid())
      return;

    m_last_received = now;
    m_ping_pending = false;

    m_data_commands = 0;
    m_data_commands_in_sequence = 0;
    m_invitation_answered = false;

    datagram_writer reply;
    command_view cmd;
    while (reader.next(cmd))
    {
      // Answers stay within one datagram of ours, whatever is asked:
      // past that, only data is still looked at.
      if (reply.size() + max_answer_bytes > max_datagram_bytes && cmd.code != command::ump_data)
        continue;

      // The answer to an invitation is many times longer than the shortest
      // invitation, and goes to whatever address is written on the datagram.
      if (cmd.code == command::invitation || cmd.code == command::invitation_with_authentication)
      {
        if (std::exchange(m_invitation_answered, true))
          continue;
      }

      on_command(cmd, reply, now);
      if (m_state == session_state::closed)
        break;
    }
    flush(reply);

    // What waited for the end of a Session Reset, after our answer to one
    if (m_state == session_state::established && !m_reset_pending && !m_waiting.empty())
    {
      const auto words = std::exchange(m_waiting, {});
      send_ump(words.data(), words.size(), now);
    }

    if (m_state == session_state::established)
    {
      deliver_in_order(now);
      check_synchronisation();
    }
  }

  /// Timers: call every few milliseconds
  void tick(uint64_t now)
  {
    switch (m_state)
    {
      case session_state::inviting:
        // A host that said "wait" is waited for as long as it says something
        if (m_invitation_pending ? now - m_last_received >= configuration.timeout
                                 : now - m_invite_started >= configuration.invitation_timeout)
        {
          // Nobody there
          datagram_writer w;
          w.bye(bye_reason::invitation_canceled);
          flush(w);
          finish(bye_reason::timeout, false);
        }
        else if (now - m_invite_sent >= configuration.invitation_retry)
        {
          send_invitation(now);
        }
        break;

      case session_state::closing:
        if (now - m_bye_sent >= 200)
        {
          if (m_bye_attempts >= 3)
          {
            finish(m_close_reason, false);
          }
          else
          {
            m_bye_attempts++;
            m_bye_sent = now;
            send_bye(m_close_reason);
          }
        }
        break;

      case session_state::authenticating:
        if (now - m_last_received >= configuration.invitation_timeout)
          finish(bye_reason::timeout, false);
        break;

      case session_state::established:
        tick_established(now);
        break;

      default:
        break;
    }
  }

private:
  struct sent_command
  {
    uint16_t sequence;
    std::vector<uint32_t> words;
  };

  struct held_command
  {
    uint16_t sequence;
    std::vector<uint32_t> words;
  };

  void set_state(session_state s)
  {
    if (m_state == s)
      return;
    m_state = s;
    if (on_state)
      on_state(s);
  }

  void finish(bye_reason reason, bool by_peer)
  {
    m_close_reason = reason;
    m_closed_by_peer = by_peer;
    set_state(session_state::closed);
  }

  void flush(const datagram_writer& w)
  {
    if (!w.empty() && send_datagram)
      send_datagram(w.bytes);
  }

  void establish(uint64_t now)
  {
    reset_streams();
    m_waiting.clear();
    m_last_sent_data = now;
    m_ping_sent = now;
    m_ping_pending = false;
    m_ping_awaited = false;
    m_confirmed = false;
    m_confirmation_pings = 0;
    m_retransmit_allowance = retransmit_allowance_max();
    m_retransmit_refilled = now;
    set_state(session_state::established);
  }

  void reset_streams()
  {
    m_next_sequence = 0;
    m_expected = 0;
    m_sent.clear();
    m_held.clear();
    m_gap_since.reset();
    m_gap_attempts = 0;
    m_idle_commands = 0;
    m_has_sent_data = false;
    m_out_of_sequence_datagrams = 0;
    m_refused_sequence.reset();
    m_requested_at.reset();
    m_reset_pending = false;
    m_retransmit_from.reset();
  }

  // For when we are the one to send a Session Reset. A peer that was waiting
  // for something of the old numbering only leaves it there when it sees
  // data of the new one (macOS): the empty commands that follow data are
  // made to go out, even if we have nothing to send.
  //
  // Until the peer says that it has started again, the data that arrives is
  // still of the old numbering, and would look like data from far ahead.
  // And we may not send any.
  void restart_streams(uint64_t now)
  {
    reset_streams();
    m_has_sent_data = true;
    m_last_sent_data = now;
    m_reset_pending = true;
    m_reset_sent = now;
    m_reset_attempts = 1;
  }

  // Commands resent on request: this many at once, and one more per
  // millisecond. A request is a few bytes and can ask for the
  // whole buffer, from an address that anybody can write on a datagram.
  static constexpr uint64_t retransmit_allowance_max() noexcept { return 256; }

  // Datagrams of data in a row without anything at or after what we expect:
  // the peer counts from somewhere else (it started again, or something made
  // us jump ahead). Both sides start again from zero.
  void check_synchronisation()
  {
    if (m_data_commands == 0)
      return;
    if (m_data_commands_in_sequence > 0)
    {
      m_out_of_sequence_datagrams = 0;
      return;
    }
    if (++m_out_of_sequence_datagrams < max_out_of_sequence_datagrams)
      return;

    restart_streams(m_last_received);
    datagram_writer w;
    w.simple(command::session_reset);
    flush(w);
  }

  void send_invitation(uint64_t now)
  {
    m_invite_sent = now;
    datagram_writer w;
    w.identity(
        command::invitation,
        configuration.shared_secret.empty() ? uint8_t{0} : uint8_t{supports_authentication},
        configuration.endpoint_name, configuration.product_instance_id);
    flush(w);
  }

  void send_bye(bye_reason reason)
  {
    datagram_writer w;
    w.bye(reason);
    flush(w);
  }

  // Appends the previous commands that still fit, oldest first, then the new one
  void send_data_command(std::span<const uint32_t> words, uint64_t now)
  {
    const uint16_t sequence = m_next_sequence++;

    datagram_writer w;
    const std::size_t fec = std::min<std::size_t>(
        static_cast<std::size_t>(std::max(configuration.forward_error_correction, 0)),
        m_sent.size());
    std::size_t first = m_sent.size() - fec;
    std::size_t budget = max_datagram_bytes - w.size() - 4 - words.size() * 4;
    // Drop the oldest repeats when they do not all fit
    for (;;)
    {
      std::size_t needed = 0;
      for (std::size_t i = first; i < m_sent.size(); i++)
        needed += 4 + m_sent[i].words.size() * 4;
      if (needed <= budget || first == m_sent.size())
        break;
      first++;
    }
    for (std::size_t i = first; i < m_sent.size(); i++)
      w.ump_data(m_sent[i].sequence, m_sent[i].words);
    w.ump_data(sequence, words);
    flush(w);

    m_sent.push_back({sequence, std::vector<uint32_t>(words.begin(), words.end())});
    while (m_sent.size() > configuration.retransmit_buffer_commands)
      m_sent.pop_front();

    m_last_sent_data = now;
    if (!words.empty())
    {
      m_has_sent_data = true;
      m_idle_commands = 0;
    }
  }

  void send_ping(uint64_t now)
  {
    m_ping_pending = true;
    m_ping_sent = now;
    // The same question until it is answered: a late answer is still one
    if (!m_ping_awaited)
      m_ping_id = m_random();
    m_ping_awaited = true;
    datagram_writer w;
    w.ping(command::ping, m_ping_id);
    flush(w);
  }

  void tick_established(uint64_t now)
  {
    // Peer gone, or not answering our Session Reset
    if (now - m_last_received >= configuration.timeout
        || (m_reset_pending && m_reset_attempts >= max_reset_attempts
            && now - m_reset_sent >= reset_retry_ms))
    {
      send_bye(bye_reason::timeout);
      finish(bye_reason::timeout, false);
      return;
    }

    // The peer is silent: ask. We are silent: say that we are still there,
    // or the peer, which only hears from us when we have data, gives up on us.
    const bool peer_silent = now - m_last_received >= configuration.ping_interval
                             && (!m_ping_pending
                                 || now - m_ping_sent >= configuration.ping_interval);
    const bool we_are_silent
        = now - std::max(m_last_sent_data, m_ping_sent) >= configuration.ping_interval;
    if (peer_silent || we_are_silent)
    {
      send_ping(now);

      // And an empty command of data with it. A peer that started again
      // without us noticing may answer pings from anybody, but will refuse
      // data that belongs to no session: that is how we learn about it.
      if (!m_reset_pending)
        send_data_command({}, now);
    }

    // Is somebody really there? A few times, as a datagram can be lost, and a
    // moment after our answer to the invitation, for it to arrive first.
    if (m_role == role::host && !m_confirmed && m_confirmation_pings < 3
        && now - m_ping_sent
               >= (m_confirmation_pings == 0 ? first_confirmation_ms : next_confirmation_ms))
    {
      m_confirmation_pings++;
      send_ping(now);
    }

    // After the last data, empty commands carry its repeats and let the
    // receiver see that it has everything.
    // Not before the rest of an answer that is still to go out: they come after it
    if (m_has_sent_data && m_idle_commands < configuration.idle_commands && !m_retransmit_from
        && !m_reset_pending)
    {
      const int repeats = std::max(configuration.forward_error_correction, 1);
      uint64_t wait = configuration.idle_first;
      if (m_idle_commands > 0 && m_idle_commands < repeats)
        wait = configuration.idle_repeat;
      else if (m_idle_commands > repeats)
        wait <<= std::min(m_idle_commands - repeats, 16);
      if (now - m_last_sent_data >= wait)
      {
        m_idle_commands++;
        send_data_command({}, now);
      }
    }

    if (m_retransmit_from && now - m_last_retransmit_request >= continuation_wait_ms)
      continue_retransmission(now);

    // Our Session Reset was not answered: again
    if (m_reset_pending && now - m_reset_sent >= reset_retry_ms)
    {
      m_reset_attempts++;
      m_reset_sent = now;
      datagram_writer w;
      w.simple(command::session_reset);
      flush(w);
    }

    // A command is missing and what follows it is waiting. Longer each time:
    // the answer takes a round trip, and asking again before that only brings
    // the same commands twice.
    if (m_gap_since
        && now - *m_gap_since >= uint64_t{configuration.recovery_wait}
                                     << std::clamp(m_gap_attempts, 0, 4))
    {
      if (m_gap_attempts >= configuration.retransmit_attempts)
      {
        // It will not come: go on without it
        skip_gap(now);
      }
      else
      {
        m_gap_attempts++;
        m_gap_since = now;
        m_requested_at = now;
        request_missing();
      }
    }
  }

  // One request per missing command, all in one datagram: some implementations
  // only resend the command a request names, whatever count it carries.
  void request_missing()
  {
    if (m_held.empty())
      return;

    datagram_writer w;
    int requests = 0;
    uint16_t sequence = m_expected;
    for (const auto& held : m_held)
    {
      for (; sequence != held.sequence && requests < max_requests_per_datagram; sequence++)
      {
        w.retransmit_request(sequence, 1);
        requests++;
      }
      sequence = static_cast<uint16_t>(held.sequence + 1);
      if (requests >= max_requests_per_datagram)
        break;
    }
    flush(w);
  }

  void skip_gap(uint64_t now)
  {
    if (!m_held.empty())
      m_expected = m_held.front().sequence;
    m_gap_since.reset();
    m_gap_attempts = 0;
    deliver_in_order(now);
  }

  // The peer has nothing before this sequence number anymore: go on without
  // what is missing before it. What is missing after it can still come, and
  // there is one error per request, all saying the same. Not further than what
  // we hold: what comes after that was never missing.
  void skip_until(uint16_t first_available, uint64_t now)
  {
    while (!m_held.empty() && sequence_after(first_available, m_expected))
    {
      const uint16_t next = m_held.front().sequence;
      m_expected = sequence_after(next, first_available) ? first_available : next;
      m_gap_since.reset();
      deliver_in_order(now);
    }
  }

  // Gives the application what is next in sequence
  void deliver_in_order(uint64_t now)
  {
    const uint16_t before = m_expected;
    while (!m_held.empty() && m_held.front().sequence == m_expected)
    {
      auto words = std::move(m_held.front().words);
      m_held.pop_front();
      m_expected++;
      if (!words.empty() && on_ump)
        on_ump(words);
    }

    if (m_held.empty())
    {
      m_gap_since.reset();
      m_gap_attempts = 0;
    }
    else if (!m_gap_since || m_expected != before)
    {
      // A new gap, or one that is being filled: a peer that resends one
      // command per request needs more rounds than a gap that never moves.
      m_gap_since = now;
      m_gap_attempts = 0;
    }
  }

  void on_ump_data(const command_view& cmd, uint64_t now)
  {
    const uint16_t sequence = cmd.specific_16();

    // Of the numbering we asked the peer to leave
    if (m_reset_pending)
      return;

    // Already delivered: a repeat
    if (sequence != m_expected && !sequence_after(sequence, m_expected))
    {
      // Several requests for the same command bring it several times, or once
      // we have gone on without it: that is no sign of another numbering.
      if (!m_requested_at || now - *m_requested_at >= late_answer_ms)
        m_data_commands++;
      return;
    }
    m_data_commands++;

    // Further ahead than loss explains: not from this stream
    if (static_cast<uint16_t>(sequence - m_expected) > max_sequence_jump)
      return;

    m_data_commands_in_sequence++;

    // Already waiting
    auto it = std::find_if(m_held.begin(), m_held.end(), [&](const held_command& h) {
      return h.sequence == sequence || sequence_after(h.sequence, sequence);
    });
    if (it != m_held.end() && it->sequence == sequence)
      return;

    held_command h{sequence, {}};
    h.words.reserve(cmd.payload.size() / 4);
    for (std::size_t i = 0; i + 4 <= cmd.payload.size(); i += 4)
    {
      const uint8_t* p = cmd.payload.data() + i;
      h.words.push_back(
          (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]);
    }
    m_held.insert(it, std::move(h));

    // Too much waiting behind one missing command: let it go
    if (m_held.size() > max_held_commands)
    {
      m_expected = m_held.front().sequence;
      m_gap_since.reset();
      m_gap_attempts = 0;
    }
  }

  void refill_retransmit_allowance(uint64_t now)
  {
    m_retransmit_allowance = std::min<uint64_t>(
        retransmit_allowance_max(), m_retransmit_allowance + (now - m_retransmit_refilled));
    m_retransmit_refilled = now;
  }

  // The rest of an answer to "everything from there on" that the allowance
  // cut short. Some receivers keep nothing that arrives out of order (macOS):
  // they take what follows the command they expect, and when that ends short
  // of where we are, what we send afterwards is too far ahead for them to ask
  // about. They are left there for good.
  //
  // Only once the peer has stopped asking: while it asks, each answer has to
  // be as long as the allowance permits, and this would spend it in crumbs.
  // Then in whole datagrams, a command per millisecond on average.
  void continue_retransmission(uint64_t now)
  {
    refill_retransmit_allowance(now);

    auto it = std::find_if(m_sent.begin(), m_sent.end(), [&](const sent_command& c) {
      return c.sequence == *m_retransmit_from;
    });
    const auto remaining = static_cast<uint64_t>(m_sent.end() - it);
    if (m_retransmit_allowance < std::min<uint64_t>(remaining, continuation_batch))
      return;

    datagram_writer w;
    for (; it != m_sent.end() && m_retransmit_allowance > 0; ++it, --m_retransmit_allowance)
    {
      if (w.size() + 4 + it->words.size() * 4 > max_datagram_bytes)
      {
        flush(w);
        w = datagram_writer{};
      }
      w.ump_data(it->sequence, it->words);
    }
    flush(w);

    if (it == m_sent.end())
    {
      m_retransmit_from.reset();
      m_idle_commands = 0;
      m_last_sent_data = now;
    }
    else
      m_retransmit_from = it->sequence;
  }

  void on_retransmit_request(const command_view& cmd, datagram_writer& reply, uint64_t now)
  {
    refill_retransmit_allowance(now);
    m_last_retransmit_request = now;

    // Some implementations send no count and one request per missing command:
    // that asks for this one. A count of zero asks for everything from there on.
    const uint16_t from = cmd.specific_16();
    uint16_t count = cmd.payload.size() >= 4
                         ? static_cast<uint16_t>((cmd.payload[0] << 8) | cmd.payload[1])
                         : uint16_t{1};

    auto it = std::find_if(m_sent.begin(), m_sent.end(), [&](const sent_command& s) {
      return s.sequence == from;
    });
    if (it == m_sent.end())
    {
      // Something we did send, and do not have anymore
      const bool gone = from != m_next_sequence && !sequence_after(from, m_next_sequence);

      // Told so already, and asked again: this peer does not go on without it
      // (macOS asks every second, forever, and delivers nothing meanwhile).
      // Starting the streams again is what gets it out of there.
      if (gone && m_refused_sequence == from && now - m_refused_at >= refused_patience_ms)
      {
        restart_streams(now);
        reply.simple(command::session_reset);
        return;
      }
      if (gone && m_refused_sequence != from)
      {
        m_refused_sequence = from;
        m_refused_at = now;
      }
      reply.retransmit_error(1, m_sent.empty() ? m_next_sequence : m_sent.front().sequence);
      // And where we are now, with the empty commands
      m_idle_commands = 0;
      m_last_sent_data = now;
      return;
    }

    const bool everything = count == 0;
    if (everything)
    {
      count = static_cast<uint16_t>(m_sent.end() - it);
      // A new place to go on from, or none
      m_retransmit_from.reset();
    }

    datagram_writer w;
    const auto first = it;
    bool several_datagrams = false;
    for (; it != m_sent.end() && count > 0 && m_retransmit_allowance > 0;
         ++it, --count, --m_retransmit_allowance)
    {
      if (w.size() + 4 + it->words.size() * 4 > max_datagram_bytes)
      {
        flush(w);
        w = datagram_writer{};
        several_datagrams = true;
      }
      w.ump_data(it->sequence, it->words);
    }

    // The command that was asked for is the one the peer cannot go on
    // without, and it went first, right when datagrams were being lost:
    // a long answer ends with it once more.
    if (several_datagrams)
    {
      if (w.size() + 4 + first->words.size() * 4 > max_datagram_bytes)
      {
        flush(w);
        w = datagram_writer{};
      }
      w.ump_data(first->sequence, first->words);
    }
    flush(w);

    if (everything && it != m_sent.end())
      m_retransmit_from = it->sequence;

    // The empty commands follow again: if this answer is lost or was cut
    // short, the peer only asks for the rest when it sees a later command.
    m_idle_commands = 0;
    m_last_sent_data = now;
  }

  static std::string text_of(std::span<const uint8_t> bytes)
  {
    std::string s(bytes.begin(), bytes.end());
    if (const auto zero = s.find('\0'); zero != std::string::npos)
      s.resize(zero);
    return s;
  }

  // Name and Product Instance Id, after `skip` bytes of something else
  bool read_identity(const command_view& cmd, std::size_t skip)
  {
    const std::size_t name_bytes = std::size_t{cmd.specific_1} * 4;
    if (cmd.payload.size() < skip + name_bytes)
      return false;
    m_remote_name = text_of(cmd.payload.subspan(skip, name_bytes));
    m_remote_piid = text_of(cmd.payload.subspan(skip + name_bytes));
    return true;
  }

  // From the system's source of randomness. Where that one is weak (it is
  // allowed to be), the time, a counter and our own generator still make
  // every nonce different; all of it goes through the hash so that a nonce
  // says nothing about the next one.
  void new_nonce(uint64_t now)
  {
    static std::atomic<uint64_t> counter{0};
    std::random_device system;
    datagram_writer seed;
    for (int i = 0; i < 8; i++)
      seed.word(static_cast<uint32_t>(system()));
    seed.word(static_cast<uint32_t>(now >> 32));
    seed.word(static_cast<uint32_t>(now));
    const uint64_t n = counter++;
    seed.word(static_cast<uint32_t>(n >> 32));
    seed.word(static_cast<uint32_t>(n));
    seed.word(static_cast<uint32_t>(m_random()));
    seed.raw(m_nonce);

    const auto digest = sha256::hash(seed.bytes);
    std::copy_n(digest.begin(), m_nonce.size(), m_nonce.begin());
  }

  void refuse_outside_session(datagram_writer& reply)
  {
    // A client that is still inviting says nothing: the host may have
    // accepted already, in an answer that was lost and will come again.
    if (m_state != session_state::closing && m_state != session_state::inviting)
      reply.bye(bye_reason::session_not_established);
  }

  void on_command(const command_view& cmd, datagram_writer& reply, uint64_t now)
  {
    switch (cmd.code)
    {
      case command::invitation:
        on_invitation(cmd, reply, now);
        break;

      case command::invitation_with_authentication:
        on_invitation_with_authentication(cmd, reply, now);
        break;

      case command::invitation_with_user_authentication:
        // We never ask for it
        if (m_role == role::host && m_state != session_state::established)
        {
          reply.bye(bye_reason::no_matching_authentication_method);
          finish(bye_reason::no_matching_authentication_method, false);
        }
        else
          reply.nak(nak_reason::command_not_expected, cmd.header);
        break;

      case command::invitation_reply_accepted:
        if (m_role == role::client && m_state == session_state::inviting)
        {
          read_identity(cmd, 0);
          establish(now);
        }
        else if (!(m_role == role::client && m_state == session_state::established))
          reply.nak(nak_reason::command_not_expected, cmd.header);
        break;

      case command::invitation_reply_pending:
        if (m_role == role::client && m_state == session_state::inviting)
        {
          // A person has to accept on the other side: keep waiting
          read_identity(cmd, 0);
          m_invitation_pending = true;
        }
        break;

      case command::invitation_reply_authentication_required:
        on_authentication_required(cmd, reply);
        break;

      case command::invitation_reply_user_authentication_required:
        if (m_role == role::client && m_state == session_state::inviting)
        {
          // We have no user name and password to give
          reply.bye(bye_reason::invitation_canceled);
          finish(bye_reason::no_matching_authentication_method, false);
        }
        break;

      case command::ping:
        if (cmd.payload.size() >= 4)
        {
          reply.begin(command::ping_reply, 1);
          reply.raw(cmd.payload.first(4));
        }
        else
          reply.nak(nak_reason::command_malformed, cmd.header);
        break;

      case command::ping_reply:
        // Having received anything already says the peer is there;
        // what is left is to refuse an answer to a question we did not ask.
        if (cmd.payload.size() < 4)
          reply.nak(nak_reason::command_malformed, cmd.header);
        else if (
            const uint32_t id = (uint32_t(cmd.payload[0]) << 24) | (uint32_t(cmd.payload[1]) << 16)
                                | (uint32_t(cmd.payload[2]) << 8) | cmd.payload[3];
            !m_ping_awaited || id != m_ping_id)
          reply.nak(nak_reason::bad_ping_reply, cmd.header);
        else
        {
          m_ping_awaited = false;
          m_confirmed = true;
        }
        break;

      case command::ump_data:
        if (m_state == session_state::established)
          on_ump_data(cmd, now);
        else
          refuse_outside_session(reply);
        break;

      case command::retransmit_request:
        if (m_state == session_state::established)
          on_retransmit_request(cmd, reply, now);
        else
          refuse_outside_session(reply);
        break;

      case command::retransmit_error:
        if (m_state != session_state::established)
          refuse_outside_session(reply);
        else if (cmd.payload.size() >= 4)
          skip_until(static_cast<uint16_t>((cmd.payload[0] << 8) | cmd.payload[1]), now);
        break;

      case command::session_reset:
        if (m_state == session_state::established)
        {
          reset_streams();
          // What came before it in this datagram belongs to the old numbering
          m_data_commands = 0;
          m_data_commands_in_sequence = 0;
          reply.simple(command::session_reset_reply);
        }
        else
          refuse_outside_session(reply);
        break;

      case command::session_reset_reply:
        if (m_state == session_state::established)
          m_reset_pending = false;
        else
          refuse_outside_session(reply);
        break;

      case command::nak:
        break;

      case command::bye:
        reply.simple(command::bye_reply);
        if (m_state != session_state::idle && m_state != session_state::closed)
          finish(static_cast<bye_reason>(cmd.specific_1), true);
        break;

      case command::bye_reply:
        if (m_state == session_state::closing)
          finish(m_close_reason, false);
        break;

      default:
        reply.nak(nak_reason::command_not_supported, cmd.header);
        break;
    }
  }

  void on_invitation(const command_view& cmd, datagram_writer& reply, uint64_t now)
  {
    if (m_role != role::host)
    {
      reply.nak(nak_reason::command_not_expected, cmd.header);
      return;
    }
    // At least one word for each of the two names (M2-124-UM, table 10)
    if (cmd.payload.size() < std::max<std::size_t>(cmd.specific_1, 2) * 4)
    {
      reply.nak(nak_reason::command_malformed, cmd.header);
      return;
    }

    if (m_state == session_state::closing)
    {
      // Still leaving
      reply.bye(m_close_reason);
      return;
    }

    if (m_state == session_state::established)
    {
      // Our answer was lost: say it again, the session goes on.
      reply.identity(
          command::invitation_reply_accepted, 0, configuration.endpoint_name,
          configuration.product_instance_id);

      // Unless data came already: then this is the client starting again from
      // the same address without having said goodbye, counting from zero.
      // The reset makes both sides do so, whichever of the two cases it is.
      if (m_expected != 0 || !m_held.empty())
      {
        restart_streams(now);
        reply.simple(command::session_reset);
      }
      return;
    }

    read_identity(cmd, 0);

    if (!configuration.shared_secret.empty())
    {
      // Asked whatever capabilities the invitation announces:
      // some clients authenticate without announcing it.
      if (m_state != session_state::authenticating)
        new_nonce(now);
      set_state(session_state::authenticating);
      reply.identity(
          command::invitation_reply_authentication_required, 0, configuration.endpoint_name,
          configuration.product_instance_id, m_nonce);
      return;
    }

    reply.identity(
        command::invitation_reply_accepted, 0, configuration.endpoint_name,
        configuration.product_instance_id);
    establish(now);
  }

  void on_invitation_with_authentication(
      const command_view& cmd, datagram_writer& reply, uint64_t now)
  {
    if (m_role != role::host)
    {
      reply.nak(nak_reason::command_not_expected, cmd.header);
      return;
    }
    if (cmd.payload.size() < 32)
    {
      reply.nak(nak_reason::command_malformed, cmd.header);
      return;
    }
    if (m_state == session_state::established)
    {
      reply.identity(
          command::invitation_reply_accepted, 0, configuration.endpoint_name,
          configuration.product_instance_id);
      return;
    }
    if (m_state != session_state::authenticating)
    {
      reply.bye(bye_reason::authentication_without_prior_invitation);
      return;
    }

    // Too soon after a wrong one. The client invites again until it is answered.
    if (now < failures->blocked_until)
      return;

    const auto expected = sha256::hash(m_nonce, configuration.shared_secret);
    if (std::equal(expected.begin(), expected.end(), cmd.payload.begin()))
    {
      reply.identity(
          command::invitation_reply_accepted, 0, configuration.endpoint_name,
          configuration.product_instance_id);
      *failures = {};
      establish(now);
      m_confirmed = true;
      return;
    }

    failures->add(now);
    if (failures->count >= 3)
    {
      reply.bye(bye_reason::authentication_failed);
      finish(bye_reason::authentication_failed, false);
    }
    else
    {
      // Wrong: once more, with a new nonce
      new_nonce(now);
      reply.identity(
          command::invitation_reply_authentication_required, 1, configuration.endpoint_name,
          configuration.product_instance_id, m_nonce);
    }
  }

  void on_authentication_required(const command_view& cmd, datagram_writer& reply)
  {
    if (m_role != role::client || m_state != session_state::inviting)
      return;
    if (cmd.payload.size() < 16 || !read_identity(cmd, 16))
    {
      reply.nak(nak_reason::command_malformed, cmd.header);
      return;
    }

    // No secret, or the one we have was refused
    if (configuration.shared_secret.empty() || cmd.specific_2 != 0)
    {
      reply.bye(bye_reason::invitation_canceled);
      finish(bye_reason::authentication_failed, false);
      return;
    }

    const auto digest = sha256::hash(cmd.payload.first(16), configuration.shared_secret);
    reply.begin(command::invitation_with_authentication, 8);
    reply.raw(digest);
    // The host is there: wait for it as long as it answers. The invitation
    // keeps going out, and brings the request again if this answer is lost.
    m_invitation_pending = true;
  }

  // What arrives at a command per millisecond while one is waited for
  static constexpr std::size_t max_held_commands = 512;
  // The longest answer to one command: a nonce and names, or names and a Session Reset
  static constexpr std::size_t max_answer_bytes = 4 + 16 + (max_endpoint_name_bytes / 4 + 1) * 4
                                                  + (max_product_instance_id_bytes / 4 + 1) * 4;
  static constexpr int max_requests_per_datagram = 64;
  // What is further ahead than this is not waited for
  static constexpr uint16_t max_sequence_jump = 4096;
  static constexpr int max_out_of_sequence_datagrams = 64;
  // An answer can still come this long after the request
  static constexpr uint64_t late_answer_ms = 1000;
  // A peer that skips what it cannot get does so well within this
  static constexpr uint64_t refused_patience_ms = 500;
  static constexpr uint64_t first_confirmation_ms = 100;
  static constexpr uint64_t next_confirmation_ms = 1000;
  // Two seconds in all: a few lost datagrams must not end the session
  static constexpr uint64_t reset_retry_ms = 200;
  static constexpr int max_reset_attempts = 10;
  static constexpr std::size_t max_waiting_words = 65536;
  static constexpr uint64_t continuation_wait_ms = 250;
  static constexpr uint64_t continuation_batch = 32;

  role m_role;
  session_state m_state = session_state::idle;
  bye_reason m_close_reason = bye_reason::unknown;
  bool m_closed_by_peer = false;

  std::string m_remote_name;
  std::string m_remote_piid;

  // Invitation
  uint64_t m_invite_started = 0;
  uint64_t m_invite_sent = 0;
  bool m_invitation_pending = false;
  std::array<uint8_t, 16> m_nonce{};

  // Liveness
  uint64_t m_last_received = 0;
  bool m_confirmed = false;
  int m_confirmation_pings = 0;
  bool m_ping_pending = false;
  // A Ping of ours has not been answered yet
  bool m_ping_awaited = false;
  uint64_t m_ping_sent = 0;
  uint32_t m_ping_id = 0;

  // Closing
  uint64_t m_bye_sent = 0;
  int m_bye_attempts = 0;

  // Sending
  uint16_t m_next_sequence = 0;
  std::deque<sent_command> m_sent;
  uint64_t m_last_sent_data = 0;
  bool m_has_sent_data = false;
  int m_idle_commands = 0;
  uint64_t m_retransmit_allowance = 0;
  uint64_t m_retransmit_refilled = 0;
  // Where the answer to a request for everything goes on
  std::optional<uint16_t> m_retransmit_from;
  uint64_t m_last_retransmit_request = 0;
  // A Session Reset of ours that the peer has not answered yet
  bool m_reset_pending = false;
  uint64_t m_reset_sent = 0;
  int m_reset_attempts = 0;
  // Words to send once it has
  std::vector<uint32_t> m_waiting;
  // The last request we could not answer
  std::optional<uint16_t> m_refused_sequence;
  uint64_t m_refused_at = 0;

  // Receiving
  uint16_t m_expected = 0;
  std::deque<held_command> m_held;
  std::optional<uint64_t> m_gap_since;
  int m_gap_attempts = 0;
  // The last time we asked for something
  std::optional<uint64_t> m_requested_at;
  // In the datagram being read
  int m_data_commands = 0;
  int m_data_commands_in_sequence = 0;
  bool m_invitation_answered = false;
  int m_out_of_sequence_datagrams = 0;

  std::minstd_rand m_random{std::random_device{}()};
};
}
