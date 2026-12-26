#pragma once

#include <libremidi/detail/polyfill.hpp>
#include <libremidi/error_handler.hpp>
#include <libremidi/message.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <tuple>
#include <utility>

// MIDI Polyphonic Expression (MPE)
// MMA Recommended Practice RP-035 (March 2018)
NAMESPACE_LIBREMIDI
{
struct mpe_protocol
{
  enum class zone_type : uint8_t
  {
    lower, // Manager = Ch1, Members = Ch2 upward
    upper  // Manager = Ch16, Members = Ch15 downward
  };

  struct zone_config
  {
    zone_type type{zone_type::lower};
    uint8_t manager_channel{1};      // 1 for lower, 16 for upper
    uint8_t num_member_channels{0};  // 0 = inactive
    uint8_t manager_pb_sensitivity{2};  // semitones, default +/- 2
    uint8_t member_pb_sensitivity{48}; // semitones, default +/- 48
  };

  // At most 15 member channels: one of the 16 is the manager.
  static constexpr uint8_t max_member_channels = 15;

  // Per-note expression, carried by a member channel
  struct note_expression
  {
    uint16_t pitch_bend{8192}; // 14-bit raw, 8192 = center
    uint8_t timbre{};          // CC74 value
    uint8_t pressure{};        // Channel aftertouch value
  };

  struct note_state
  {
    uint8_t channel{};         // 1-16
    uint8_t note{};            // 0-127
    uint8_t strike_velocity{}; // Note On velocity
    uint16_t pitch_bend{8192}; // 14-bit raw, 8192 = center
    uint8_t timbre{};          // CC74 value
    uint8_t pressure{};        // Channel aftertouch value
    bool active{};
    uint32_t strikes{1};       // How many Note Offs it waits for
  };

  // Parsed event types for variant-based dispatch

  struct zone_configured
  {
    zone_type zone;
    uint8_t num_member_channels; // 0 = deactivated
  };

  struct note_on
  {
    zone_type zone;
    uint8_t channel;
    uint8_t note;
    uint8_t velocity;
  };

  struct note_off
  {
    zone_type zone;
    uint8_t channel;
    uint8_t note;
    uint8_t velocity;
  };

  struct note_pitch_bend
  {
    zone_type zone;
    uint8_t channel;
    uint16_t value; // 14-bit raw, 8192 = center
  };

  struct note_timbre
  {
    zone_type zone;
    uint8_t channel;
    uint8_t value; // CC74, 0-127
  };

  struct note_pressure
  {
    zone_type zone;
    uint8_t channel;
    uint8_t value; // Channel aftertouch, 0-127
  };

  struct zone_pitch_bend
  {
    zone_type zone;
    uint16_t value; // 14-bit raw
  };

  struct zone_timbre
  {
    zone_type zone;
    uint8_t value;
  };

  struct zone_pressure
  {
    zone_type zone;
    uint8_t value;
  };

  struct zone_control_change
  {
    zone_type zone;
    uint8_t cc;
    uint8_t value;
  };

  struct zone_program_change
  {
    zone_type zone;
    uint8_t program;
  };

  struct pb_sensitivity_changed
  {
    zone_type zone;
    uint8_t channel;
    uint8_t semitones;
    bool is_manager;
  };

  using event_variant = libremidi::variant<
      zone_configured, note_on, note_off, note_pitch_bend, note_timbre, note_pressure,
      zone_pitch_bend, zone_timbre, zone_pressure, zone_control_change, zone_program_change,
      pb_sensitivity_changed>;

  // --- Message builders ---

  // MCM: RPN 0x00/0x06 + Data Entry on manager channel
  static std::array<libremidi::message, 4> make_mcm(zone_type zone, uint8_t num_member_channels)
  {
    using ce = libremidi::channel_events;
    const uint8_t ch = (zone == zone_type::lower) ? 1 : 16;
    num_member_channels = std::min(num_member_channels, max_member_channels);
    return {{
        ce::control_change(ch, 101, 0x00), // RPN MSB
        ce::control_change(ch, 100, 0x06), // RPN LSB (0x0006 = MPE Configuration)
        ce::control_change(ch, 6, num_member_channels), // Data Entry MSB
        ce::control_change(ch, 38, 0x00),               // Data Entry LSB
    }};
  }

  // Pitch Bend Sensitivity: RPN 0x00/0x00 + Data Entry
  static std::array<libremidi::message, 4>
  make_pitch_bend_sensitivity(uint8_t channel, uint8_t semitones, uint8_t cents = 0)
  {
    using ce = libremidi::channel_events;
    return {{
        ce::control_change(channel, 101, 0x00), // RPN MSB
        ce::control_change(channel, 100, 0x00), // RPN LSB (0x0000 = PB Sensitivity)
        ce::control_change(channel, 6, semitones), // Data Entry MSB
        ce::control_change(channel, 38, cents),    // Data Entry LSB
    }};
  }

  // RPN Null: closes the current RPN parameter selection
  static std::array<libremidi::message, 2> make_rpn_null(uint8_t channel)
  {
    using ce = libremidi::channel_events;
    return {{
        ce::control_change(channel, 101, 0x7F), // RPN MSB
        ce::control_change(channel, 100, 0x7F), // RPN LSB
    }};
  }

  // Convenience wrappers for per-note expression messages
  static libremidi::message make_note_on(uint8_t channel, uint8_t note, uint8_t velocity)
  {
    return libremidi::channel_events::note_on(channel, note, velocity);
  }

  static libremidi::message make_note_off(uint8_t channel, uint8_t note, uint8_t velocity)
  {
    return libremidi::channel_events::note_off(channel, note, velocity);
  }

  static libremidi::message make_pitch_bend(uint8_t channel, uint16_t value)
  {
    return libremidi::channel_events::pitch_bend(channel, static_cast<int>(value));
  }

  static libremidi::message make_timbre(uint8_t channel, uint8_t value)
  {
    return libremidi::channel_events::control_change(channel, 74, value);
  }

  static libremidi::message make_pressure(uint8_t channel, uint8_t value)
  {
    return libremidi::channel_events::aftertouch(channel, value);
  }

  // --- Zone helpers ---

  static bool is_manager_channel(const zone_config& zone, uint8_t channel)
  {
    return zone.num_member_channels > 0 && channel == zone.manager_channel;
  }

  static bool is_member_channel(const zone_config& zone, uint8_t channel)
  {
    if (zone.num_member_channels == 0)
      return false;
    auto [first, last] = member_channel_range(zone);
    return channel >= first && channel <= last;
  }

  // Returns {first_member, last_member} inclusive, 1-indexed
  static std::pair<uint8_t, uint8_t> member_channel_range(const zone_config& zone)
  {
    const uint8_t count = std::min(zone.num_member_channels, max_member_channels);
    if (zone.type == zone_type::lower)
      return {2, static_cast<uint8_t>(1 + count)};
    else
      return {static_cast<uint8_t>(16 - count), 15};
  }
};

struct mpe_configuration
{
  //! How to send MIDI messages to the device.
  //! Note: this function *will* be called from different threads,
  //! thus it has to be thread-safe.
  std::function<void(libremidi::message&&)> midi_out;

  //! Called when an MPE event is received.
  std::function<void(const mpe_protocol::event_variant&)> on_event;

  //! Initial zone setup. Inactive by default.
  //! If both zones need the same channels, the lower one has them.
  mpe_protocol::zone_config lower_zone{mpe_protocol::zone_type::lower, 1, 0, 2, 48};
  mpe_protocol::zone_config upper_zone{mpe_protocol::zone_type::upper, 16, 0, 2, 48};

  libremidi::midi_error_callback on_error{};
};

struct mpe_processor : libremidi::error_handler
{
  mpe_configuration configuration;
  mpe_protocol impl;

  // Zone state
  mpe_protocol::zone_config lower_zone;
  mpe_protocol::zone_config upper_zone;

  // Per-channel RPN state machine
  struct rpn_state
  {
    uint8_t rpn_msb{0x7F};
    uint8_t rpn_lsb{0x7F};

    // The two bytes can come in any order. 0x7F is the null RPN.
    bool selected() const noexcept { return rpn_msb != 0x7F && rpn_lsb != 0x7F; }
  };
  std::array<rpn_state, 16> channel_rpn{};

  // Active note tracking (receiver)
  // Room for every note of every member channel: each note_on event has its note_off
  static constexpr int max_active_notes = mpe_protocol::max_member_channels * 128;
  std::array<mpe_protocol::note_state, max_active_notes> notes{};
  int note_count{};

  // Last expression received on each channel (receiver).
  // Controllers send it before the Note On that it applies to.
  std::array<mpe_protocol::note_expression, 16> channel_expression{};

  // Channel allocation state (sender)
  static constexpr uint8_t no_note = 0xFF;
  struct channel_alloc_state
  {
    int active_note_count{};
    std::array<uint8_t, 128> active_notes{}; // How many times each note is on
    uint8_t last_note{no_note};
    uint32_t last_note_on_seq{};
    uint32_t last_note_off_seq{};
  };
  std::array<channel_alloc_state, 16> channels{};
  uint32_t alloc_sequence{};

  explicit mpe_processor(mpe_configuration conf)
      : configuration{std::move(conf)}
  {
    assert(configuration.midi_out);

    if (!configuration.on_error)
      configuration.on_error = [](std::string_view s, auto&&...) {
        std::fprintf(stderr, "libremidi: mpe error: %s\n", s.data());
      };

    if (!configuration.on_event)
      configuration.on_event = [](auto&&...) {};

    lower_zone = configuration.lower_zone;
    upper_zone = configuration.upper_zone;
    lower_zone.type = mpe_protocol::zone_type::lower;
    lower_zone.manager_channel = 1;
    upper_zone.type = mpe_protocol::zone_type::upper;
    upper_zone.manager_channel = 16;

    lower_zone.num_member_channels
        = std::min(lower_zone.num_member_channels, mpe_protocol::max_member_channels);
    upper_zone.num_member_channels
        = std::min(upper_zone.num_member_channels, channels_left(lower_zone.num_member_channels));
  }

  // ---- Output API (sender) ----

  void configure_zone(mpe_protocol::zone_type zone, uint8_t num_member_channels)
  {
    num_member_channels = std::min(num_member_channels, mpe_protocol::max_member_channels);

    auto& z = get_zone(zone);
    auto& other = get_other_zone(zone);

    if (take_channels(zone, num_member_channels, true) && other.num_member_channels == 0)
    {
      for (auto& msg : mpe_protocol::make_mcm(other.type, 0))
        configuration.midi_out(std::move(msg));
      send_rpn_null(other.manager_channel);
    }

    // Send MCM
    for (auto& msg : mpe_protocol::make_mcm(zone, num_member_channels))
      configuration.midi_out(std::move(msg));

    // Reset with the previous channel range, before it changes
    reset_zone(zone, true);
    z.num_member_channels = num_member_channels;

    if (num_member_channels > 0)
    {
      // Send PB sensitivity on manager channel
      for (auto& msg :
           mpe_protocol::make_pitch_bend_sensitivity(z.manager_channel, z.manager_pb_sensitivity))
        configuration.midi_out(std::move(msg));

      // Send PB sensitivity on each member channel
      auto [first, last] = mpe_protocol::member_channel_range(z);
      for (uint8_t ch = first; ch <= last; ++ch)
        for (auto& msg : mpe_protocol::make_pitch_bend_sensitivity(ch, z.member_pb_sensitivity))
          configuration.midi_out(std::move(msg));

      // Send RPN null on all affected channels
      send_rpn_null(z.manager_channel);
      for (uint8_t ch = first; ch <= last; ++ch)
        send_rpn_null(ch);
    }
    else
    {
      send_rpn_null(z.manager_channel);
    }
  }

  void deactivate_zone(mpe_protocol::zone_type zone) { configure_zone(zone, 0); }

  void set_pitch_bend_sensitivity(uint8_t channel, uint8_t semitones, uint8_t cents = 0)
  {
    for (auto& msg : mpe_protocol::make_pitch_bend_sensitivity(channel, semitones, cents))
      configuration.midi_out(std::move(msg));
    send_rpn_null(channel);
  }

  // Allocate a member channel and send Note On.
  // Returns the allocated channel (1-16), or 0 if nothing was sent: the zone is
  // inactive, or the velocity is 0, which means Note Off.
  // The channel keeps the expression of the previous note that used it:
  // use the overload below to set the expression that the note starts with.
  uint8_t send_note_on(mpe_protocol::zone_type zone, uint8_t note, uint8_t velocity)
  {
    const uint8_t ch = velocity > 0 ? acquire_channel(zone, note) : 0;
    if (ch != 0)
      configuration.midi_out(mpe_protocol::make_note_on(ch, note, velocity));
    return ch;
  }

  // Same, but sends the initial expression of the note before its Note On.
  uint8_t send_note_on(
      mpe_protocol::zone_type zone, uint8_t note, uint8_t velocity,
      const mpe_protocol::note_expression& initial)
  {
    const uint8_t ch = velocity > 0 ? acquire_channel(zone, note) : 0;
    if (ch != 0)
    {
      send_pitch_bend(ch, initial.pitch_bend);
      send_timbre(ch, initial.timbre);
      send_pressure(ch, initial.pressure);
      configuration.midi_out(mpe_protocol::make_note_on(ch, note, velocity));
    }
    return ch;
  }

  void send_note_off(uint8_t channel, uint8_t note, uint8_t velocity)
  {
    configuration.midi_out(mpe_protocol::make_note_off(channel, note, velocity));
    release_channel(channel, note);
  }

  void send_pitch_bend(uint8_t channel, uint16_t value)
  {
    configuration.midi_out(mpe_protocol::make_pitch_bend(channel, value));
  }

  void send_timbre(uint8_t channel, uint8_t value)
  {
    configuration.midi_out(mpe_protocol::make_timbre(channel, value));
  }

  void send_pressure(uint8_t channel, uint8_t value)
  {
    configuration.midi_out(mpe_protocol::make_pressure(channel, value));
  }

  // These send nothing when the zone is inactive: its manager channel can be a
  // member channel of the other one.
  void send_zone_pitch_bend(mpe_protocol::zone_type zone, uint16_t value)
  {
    auto& z = get_zone(zone);
    if (z.num_member_channels == 0)
      return;
    configuration.midi_out(mpe_protocol::make_pitch_bend(z.manager_channel, value));
  }

  void send_zone_timbre(mpe_protocol::zone_type zone, uint8_t value)
  {
    auto& z = get_zone(zone);
    if (z.num_member_channels == 0)
      return;
    configuration.midi_out(mpe_protocol::make_timbre(z.manager_channel, value));
  }

  void send_zone_pressure(mpe_protocol::zone_type zone, uint8_t value)
  {
    auto& z = get_zone(zone);
    if (z.num_member_channels == 0)
      return;
    configuration.midi_out(mpe_protocol::make_pressure(z.manager_channel, value));
  }

  void send_zone_control(mpe_protocol::zone_type zone, uint8_t cc, uint8_t value)
  {
    auto& z = get_zone(zone);
    if (z.num_member_channels == 0)
      return;
    configuration.midi_out(
        libremidi::channel_events::control_change(z.manager_channel, cc, value));

    if (cc == 120 || cc == 123) // All Sound Off, All Notes Off
    {
      const auto [first, last] = mpe_protocol::member_channel_range(z);
      for (int ch = first; ch <= last; ++ch)
      {
        auto& cs = channels[ch - 1];
        if (cs.active_note_count > 0)
          cs.last_note_off_seq = ++alloc_sequence;
        cs.active_notes = {};
        cs.active_note_count = 0;
        // The same note played again goes to another channel if possible: the
        // key which is still held would stop it when it is released
        cs.last_note = no_note;
      }
    }
  }

  void send_zone_program(mpe_protocol::zone_type zone, uint8_t program)
  {
    auto& z = get_zone(zone);
    if (z.num_member_channels == 0)
      return;
    configuration.midi_out(
        libremidi::channel_events::program_change(z.manager_channel, program));
  }

  // ---- Input API (receiver) ----

  void on_midi(const libremidi::message& message)
  {
    if (message.empty())
      return;

    auto type = message.get_message_type();
    uint8_t ch = message.get_channel();

    if (ch == 0) // System messages: not MPE-relevant
      return;

    // Ignore truncated messages
    const bool one_data_byte = type == libremidi::message_type::PROGRAM_CHANGE
                               || type == libremidi::message_type::AFTERTOUCH;
    if (message.size() < (one_data_byte ? 2u : 3u))
      return;

    // CCs on Ch1/Ch16 must always be processed for MCM detection,
    // even when no zone is currently active.
    if (type == libremidi::message_type::CONTROL_CHANGE && (ch == 1 || ch == 16))
    {
      bool is_manager = false;
      auto* zone = classify_channel(ch, is_manager);
      // If no zone claims this channel, treat it as a potential manager
      // (MCM can arrive before any zone is configured)
      on_control_change(ch, message[1], message[2], zone, zone ? is_manager : true);
      return;
    }

    bool is_manager = false;
    auto* zone = classify_channel(ch, is_manager);
    if (!zone)
      return;

    switch (type)
    {
      case libremidi::message_type::NOTE_ON: {
        uint8_t note = message[1];
        uint8_t vel = message[2];

        if (is_manager)
          break; // Notes on manager channel are not standard MPE practice

        if (vel == 0)
        {
          // NoteOn velocity 0 = NoteOff velocity 64 per spec
          remove_active_note(ch, note);
          configuration.on_event(mpe_protocol::note_off{zone->type, ch, note, 64});
        }
        else
        {
          add_active_note(ch, note, vel);
          configuration.on_event(mpe_protocol::note_on{zone->type, ch, note, vel});
        }
        break;
      }
      case libremidi::message_type::NOTE_OFF: {
        if (is_manager)
          break;

        uint8_t note = message[1];
        uint8_t vel = message[2];
        remove_active_note(ch, note);
        configuration.on_event(mpe_protocol::note_off{zone->type, ch, note, vel});
        break;
      }
      case libremidi::message_type::PITCH_BEND: {
        uint16_t value = static_cast<uint16_t>(message.bytes[2]) * 128 + message.bytes[1];
        if (is_manager)
        {
          configuration.on_event(mpe_protocol::zone_pitch_bend{zone->type, value});
        }
        else
        {
          update_note_pitch_bend(ch, value);
          configuration.on_event(mpe_protocol::note_pitch_bend{zone->type, ch, value});
        }
        break;
      }
      case libremidi::message_type::AFTERTOUCH: {
        uint8_t value = message[1];
        if (is_manager)
        {
          configuration.on_event(mpe_protocol::zone_pressure{zone->type, value});
        }
        else
        {
          update_note_pressure(ch, value);
          configuration.on_event(mpe_protocol::note_pressure{zone->type, ch, value});
        }
        break;
      }
      case libremidi::message_type::CONTROL_CHANGE: {
        uint8_t cc = message[1];
        uint8_t value = message[2];
        on_control_change(ch, cc, value, zone, is_manager);
        break;
      }
      case libremidi::message_type::PROGRAM_CHANGE: {
        if (is_manager)
          configuration.on_event(mpe_protocol::zone_program_change{zone->type, message[1]});
        break;
      }
      default:
        break;
    }
  }

private:
  void send_rpn_null(uint8_t channel)
  {
    for (auto& msg : mpe_protocol::make_rpn_null(channel))
      configuration.midi_out(std::move(msg));
  }

  mpe_protocol::zone_config& get_zone(mpe_protocol::zone_type zone)
  {
    return zone == mpe_protocol::zone_type::lower ? lower_zone : upper_zone;
  }

  const mpe_protocol::zone_config& get_zone(mpe_protocol::zone_type zone) const
  {
    return zone == mpe_protocol::zone_type::lower ? lower_zone : upper_zone;
  }

  mpe_protocol::zone_config& get_other_zone(mpe_protocol::zone_type zone)
  {
    return zone == mpe_protocol::zone_type::lower ? upper_zone : lower_zone;
  }

  // Classify a channel as belonging to a zone.
  // Returns the zone config pointer and sets is_manager. Returns nullptr if unassigned.
  const mpe_protocol::zone_config* classify_channel(uint8_t channel, bool& is_manager) const
  {
    if (mpe_protocol::is_manager_channel(lower_zone, channel))
    {
      is_manager = true;
      return &lower_zone;
    }
    if (mpe_protocol::is_member_channel(lower_zone, channel))
    {
      is_manager = false;
      return &lower_zone;
    }
    if (mpe_protocol::is_manager_channel(upper_zone, channel))
    {
      is_manager = true;
      return &upper_zone;
    }
    if (mpe_protocol::is_member_channel(upper_zone, channel))
    {
      is_manager = false;
      return &upper_zone;
    }
    return nullptr;
  }

  // Non-const overload for input processing that may modify zone state
  mpe_protocol::zone_config* classify_channel_mut(uint8_t channel, bool& is_manager)
  {
    if (mpe_protocol::is_manager_channel(lower_zone, channel))
    {
      is_manager = true;
      return &lower_zone;
    }
    if (mpe_protocol::is_member_channel(lower_zone, channel))
    {
      is_manager = false;
      return &lower_zone;
    }
    if (mpe_protocol::is_manager_channel(upper_zone, channel))
    {
      is_manager = true;
      return &upper_zone;
    }
    if (mpe_protocol::is_member_channel(upper_zone, channel))
    {
      is_manager = false;
      return &upper_zone;
    }
    return nullptr;
  }

  void on_control_change(
      uint8_t ch, uint8_t cc, uint8_t value, const mpe_protocol::zone_config* zone,
      bool is_manager)
  {
    auto& rpn = channel_rpn[ch - 1];

    switch (cc)
    {
      case 101: // RPN MSB
        rpn.rpn_msb = value;
        return;
      case 100: // RPN LSB
        rpn.rpn_lsb = value;
        return;
      case 99: // NRPN MSB
      case 98: // NRPN LSB
        // The next data entry is for the NRPN, not for the last RPN
        rpn = {};
        break;
      case 121: // Reset All Controllers, as defined by MIDI RP-015
        rpn = {};
        if (zone)
          reset_controllers(ch, *zone, is_manager);
        break;
      case 6: // Data Entry MSB
        if (rpn.selected())
        {
          on_rpn_data_entry(ch, rpn.rpn_msb, rpn.rpn_lsb, value);
          return;
        }
        break;
      case 38: // Data Entry LSB - part of RPN sequence, consume silently
        if (rpn.selected())
          return;
        break;
    }

    // Non-RPN CC: dispatch as expression or zone control
    // zone may be nullptr if this CC arrived on Ch1/Ch16 before any zone is configured
    if (!zone)
      return;

    if (cc == 120 || cc == 123) // All Sound Off, All Notes Off
    {
      if (is_manager)
      {
        const auto [first, last] = mpe_protocol::member_channel_range(*zone);
        release_active_notes(zone->type, first, last);
      }
      else
      {
        release_active_notes(zone->type, ch, ch);
      }
    }

    if (cc == 74)
    {
      if (is_manager)
      {
        configuration.on_event(mpe_protocol::zone_timbre{zone->type, value});
      }
      else
      {
        update_note_timbre(ch, value);
        configuration.on_event(mpe_protocol::note_timbre{zone->type, ch, value});
      }
    }
    else if (is_manager)
    {
      configuration.on_event(mpe_protocol::zone_control_change{zone->type, cc, value});
    }
  }

  void reset_controllers(uint8_t ch, const mpe_protocol::zone_config& zone, bool is_manager)
  {
    if (is_manager)
    {
      configuration.on_event(mpe_protocol::zone_pitch_bend{zone.type, 8192});
      configuration.on_event(mpe_protocol::zone_pressure{zone.type, 0});
    }
    else
    {
      update_note_pitch_bend(ch, 8192);
      update_note_pressure(ch, 0);
      configuration.on_event(mpe_protocol::note_pitch_bend{zone.type, ch, 8192});
      configuration.on_event(mpe_protocol::note_pressure{zone.type, ch, 0});
    }
  }

  void on_rpn_data_entry(uint8_t ch, uint8_t rpn_msb, uint8_t rpn_lsb, uint8_t data_msb)
  {
    if (rpn_msb == 0x00 && rpn_lsb == 0x06)
    {
      // MCM: MPE Configuration Message
      // Only valid on Ch1 (lower) or Ch16 (upper)
      if (ch == 1)
        apply_mcm(mpe_protocol::zone_type::lower, data_msb);
      else if (ch == 16)
        apply_mcm(mpe_protocol::zone_type::upper, data_msb);
    }
    else if (rpn_msb == 0x00 && rpn_lsb == 0x00)
    {
      // Pitch Bend Sensitivity
      bool is_manager = false;
      auto* zone = classify_channel_mut(ch, is_manager);
      if (zone)
      {
        if (is_manager)
          zone->manager_pb_sensitivity = data_msb;
        else
          zone->member_pb_sensitivity = data_msb;

        configuration.on_event(
            mpe_protocol::pb_sensitivity_changed{zone->type, ch, data_msb, is_manager});
      }
    }
  }

  void apply_mcm(mpe_protocol::zone_type zone_type, uint8_t num_member_channels)
  {
    // 16-127 are not valid channel counts
    if (num_member_channels > mpe_protocol::max_member_channels)
      return;

    auto& z = get_zone(zone_type);
    // The notes that were sent go on: they still are on their channels
    take_channels(zone_type, num_member_channels, false);

    reset_zone(zone_type, false);
    z.num_member_channels = num_member_channels;

    // Reset PB sensitivity to defaults
    if (num_member_channels > 0)
    {
      z.manager_pb_sensitivity = 2;
      z.member_pb_sensitivity = 48;
    }

    configuration.on_event(mpe_protocol::zone_configured{zone_type, num_member_channels});
  }

  // How many member channels a zone leaves to the other one
  static uint8_t channels_left(uint8_t num_member_channels)
  {
    if (num_member_channels == 0)
      return mpe_protocol::max_member_channels;
    // 14 when both managers have their own channel
    return static_cast<uint8_t>(std::max(0, 14 - num_member_channels));
  }

  // The most recent zone takes the channels it needs from the other one, which
  // keeps the rest and is deactivated when nothing is left (M1-100-UM, 2.2.1).
  // sent: this is our configuration, not a received one.
  // Returns true if the other zone changed.
  bool take_channels(mpe_protocol::zone_type zone, uint8_t num_member_channels, bool sent)
  {
    auto& other = get_other_zone(zone);
    if (num_member_channels == 0)
      return false;

    const auto left = channels_left(num_member_channels);
    if (other.num_member_channels <= left)
      return false;

    const auto [first, last] = mpe_protocol::member_channel_range(other);
    if (other.type == mpe_protocol::zone_type::lower)
      reset_channels(other.type, first + left, last, sent);
    else
      reset_channels(other.type, first, last - left, sent);
    other.num_member_channels = left;
    configuration.on_event(mpe_protocol::zone_configured{other.type, left});
    return true;
  }

  void reset_zone(mpe_protocol::zone_type zone_type, bool sent)
  {
    const auto& z = get_zone(zone_type);
    if (z.num_member_channels == 0)
      return;

    const auto [first, last] = mpe_protocol::member_channel_range(z);
    reset_channels(zone_type, first, last, sent);
  }

  // Stop the notes and forget the state of channels which enter or leave a zone
  void reset_channels(mpe_protocol::zone_type zone, int first, int last, bool sent)
  {
    release_active_notes(zone, static_cast<uint8_t>(first), static_cast<uint8_t>(last));
    for (int ch = first; ch <= last; ++ch)
    {
      if (sent)
        channels[ch - 1] = {};
      channel_expression[ch - 1] = {};
    }
  }

  // Allocate a channel and mark it as used by the note
  uint8_t acquire_channel(mpe_protocol::zone_type zone, uint8_t note)
  {
    const uint8_t ch = allocate_channel(zone, note);
    if (ch == 0)
      return 0;

    auto& cs = channels[ch - 1];
    if (auto& count = cs.active_notes[note & 0x7F]; count < 255)
    {
      count++;
      cs.active_note_count++;
    }
    cs.last_note = note;
    cs.last_note_on_seq = ++alloc_sequence;
    return ch;
  }

  // Channel allocation for sender
  uint8_t allocate_channel(mpe_protocol::zone_type zone, uint8_t note)
  {
    auto& z = get_zone(zone);
    if (z.num_member_channels == 0)
      return 0;

    auto [first, last] = mpe_protocol::member_channel_range(z);

    // Pass 1: find a free channel that recently had the same note
    uint8_t best_same_note = 0;
    uint32_t best_same_seq = 0;
    // Pass 2: find any free channel (oldest release = LRU)
    uint8_t best_free = 0;
    uint32_t best_free_seq = UINT32_MAX;

    for (uint8_t ch = first; ch <= last; ++ch)
    {
      auto& cs = channels[ch - 1];
      if (cs.active_note_count == 0)
      {
        // Free channel
        if (cs.last_note == note && cs.last_note_off_seq > best_same_seq)
        {
          best_same_note = ch;
          best_same_seq = cs.last_note_off_seq;
        }
        if (cs.last_note_off_seq < best_free_seq)
        {
          best_free = ch;
          best_free_seq = cs.last_note_off_seq;
        }
      }
    }

    if (best_same_note != 0)
      return best_same_note;
    if (best_free != 0)
      return best_free;

    // All channels occupied: share one, if possible not one which plays the same
    // note since they could not be told apart, with the fewest notes, and among
    // these the one whose last note is the oldest
    const auto rank = [&](uint8_t ch) {
      const auto& cs = channels[ch - 1];
      return std::make_tuple(
          cs.active_notes[note & 0x7F], cs.active_note_count, cs.last_note_on_seq);
    };
    uint8_t steal = first;
    for (uint8_t ch = first; ch <= last; ++ch)
      if (rank(ch) < rank(steal))
        steal = ch;
    return steal;
  }

  void release_channel(uint8_t channel, uint8_t note)
  {
    if (channel == 0 || channel > 16)
      return;

    // Late Note Offs, for notes which were stopped already, do not free the
    // channel of a newer one
    auto& cs = channels[channel - 1];
    auto& count = cs.active_notes[note & 0x7F];
    if (count == 0)
      return;
    count--;
    cs.active_note_count--;
    cs.last_note_off_seq = ++alloc_sequence;
  }

  // Note tracking helpers
  mpe_protocol::note_state* find_active_note(uint8_t channel, uint8_t note)
  {
    for (int i = 0; i < note_count; ++i)
      if (notes[i].channel == channel && notes[i].note == note && notes[i].active)
        return &notes[i];
    return nullptr;
  }

  void add_active_note(uint8_t channel, uint8_t note, uint8_t velocity)
  {
    const auto& expr = channel_expression[channel - 1];

    // Check if note already exists on this channel (replace)
    if (auto* existing = find_active_note(channel, note))
    {
      existing->strikes++;
      existing->strike_velocity = velocity;
      existing->pitch_bend = expr.pitch_bend;
      existing->timbre = expr.timbre;
      existing->pressure = expr.pressure;
      return;
    }

    if (note_count < max_active_notes)
    {
      notes[note_count++] = {channel,     note,          velocity, expr.pitch_bend,
                             expr.timbre, expr.pressure, true,     1};
    }
  }

  void remove_active_note(uint8_t channel, uint8_t note)
  {
    for (int i = 0; i < note_count; ++i)
    {
      if (notes[i].channel == channel && notes[i].note == note && notes[i].active)
      {
        if (--notes[i].strikes > 0)
          return;
        notes[i] = notes[note_count - 1];
        note_count--;
        return;
      }
    }
  }

  // Stop tracking the notes of these channels, with a note_off event for each note_on
  void release_active_notes(mpe_protocol::zone_type zone, uint8_t first, uint8_t last)
  {
    for (int i = 0; i < note_count;)
    {
      const auto n = notes[i];
      if (n.channel < first || n.channel > last)
      {
        i++;
        continue;
      }
      notes[i] = notes[note_count - 1];
      note_count--;
      for (uint32_t k = 0; k < n.strikes; ++k)
        configuration.on_event(mpe_protocol::note_off{zone, n.channel, n.note, 64});
    }
  }

  void update_note_pitch_bend(uint8_t channel, uint16_t value)
  {
    channel_expression[channel - 1].pitch_bend = value;
    for (int i = 0; i < note_count; ++i)
      if (notes[i].channel == channel && notes[i].active)
        notes[i].pitch_bend = value;
  }

  void update_note_timbre(uint8_t channel, uint8_t value)
  {
    channel_expression[channel - 1].timbre = value;
    for (int i = 0; i < note_count; ++i)
      if (notes[i].channel == channel && notes[i].active)
        notes[i].timbre = value;
  }

  void update_note_pressure(uint8_t channel, uint8_t value)
  {
    channel_expression[channel - 1].pressure = value;
    for (int i = 0; i < note_count; ++i)
      if (notes[i].channel == channel && notes[i].active)
        notes[i].pressure = value;
  }
};
}
