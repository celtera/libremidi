#include <libremidi/libremidi.hpp>
#include <libremidi/protocols/mpe.hpp>

#if defined(_WIN32) && __has_include(<winrt/base.h>)
  #include <winrt/base.h>
#endif

#include <chrono>
#include <cmath>
#include <iostream>
#include <thread>

// This example demonstrates both the sender and receiver sides of MPE.
//
// The receiver listens for MPE input, parsing zone configuration,
// per-note expression (pitch bend, slide/CC74, pressure), and
// zone-wide messages.
//
// The sender configures a lower zone and plays a short sequence
// with per-note expression modulation.

static void run_receiver(libremidi::API api)
{
  libremidi::observer observer{{.track_any = true}, api};
  const auto ports = observer.get_input_ports();
  if (ports.empty())
  {
    std::cerr << "No input ports available.\n";
    return;
  }

  // Set up the MPE processor in receiver mode
  libremidi::mpe_processor mpe{{
      .midi_out = [](libremidi::message&&) {},
      .on_event =
          [](const libremidi::mpe_protocol::event_variant& ev)
      {
        using mpe = libremidi::mpe_protocol;
        libremidi::visit(
            [](auto&& e)
            {
              using T = std::decay_t<decltype(e)>;
              if constexpr (std::is_same_v<T, mpe::zone_configured>)
              {
                std::cerr << "Zone configured: "
                          << (e.zone == mpe::zone_type::lower ? "lower" : "upper")
                          << " members=" << (int)e.num_member_channels << "\n";
              }
              else if constexpr (std::is_same_v<T, mpe::note_on>)
              {
                std::cerr << "Note ON:  ch=" << (int)e.channel << " note=" << (int)e.note
                          << " vel=" << (int)e.velocity << "\n";
              }
              else if constexpr (std::is_same_v<T, mpe::note_off>)
              {
                std::cerr << "Note OFF: ch=" << (int)e.channel << " note=" << (int)e.note
                          << " vel=" << (int)e.velocity << "\n";
              }
              else if constexpr (std::is_same_v<T, mpe::note_pitch_bend>)
              {
                std::cerr << "Note PB:  ch=" << (int)e.channel << " value=" << e.value << "\n";
              }
              else if constexpr (std::is_same_v<T, mpe::note_timbre>)
              {
                std::cerr << "Note CC74: ch=" << (int)e.channel << " value=" << (int)e.value
                          << "\n";
              }
              else if constexpr (std::is_same_v<T, mpe::note_pressure>)
              {
                std::cerr << "Note AT:  ch=" << (int)e.channel << " value=" << (int)e.value
                          << "\n";
              }
              else if constexpr (std::is_same_v<T, mpe::zone_pitch_bend>)
              {
                std::cerr << "Zone PB:  value=" << e.value << "\n";
              }
              else if constexpr (std::is_same_v<T, mpe::zone_pressure>)
              {
                std::cerr << "Zone AT:  value=" << (int)e.value << "\n";
              }
              else if constexpr (std::is_same_v<T, mpe::zone_control_change>)
              {
                std::cerr << "Zone CC:  cc=" << (int)e.cc << " value=" << (int)e.value << "\n";
              }
              else if constexpr (std::is_same_v<T, mpe::zone_program_change>)
              {
                std::cerr << "Zone PC:  program=" << (int)e.program << "\n";
              }
              else if constexpr (std::is_same_v<T, mpe::pb_sensitivity_changed>)
              {
                std::cerr << "PB sens:  ch=" << (int)e.channel
                          << " semitones=" << (int)e.semitones
                          << (e.is_manager ? " (manager)" : " (member)") << "\n";
              }
              else if constexpr (std::is_same_v<T, mpe::zone_timbre>)
              {
                std::cerr << "Zone CC74: value=" << (int)e.value << "\n";
              }
            },
            ev);
      },
  }};

  // Open the first available input port
  const auto& port = ports.front();
  std::cerr << "Listening on: " << port.port_name << "\n";

  libremidi::midi_in midi_in{
      {.on_message = [&](const libremidi::message& msg) { mpe.on_midi(msg); }}, api};

  if (auto err = midi_in.open_port(port); err != stdx::error{})
  {
    std::cerr << "Failed to open input port.\n";
    return;
  }

  std::cerr << "Receiving MPE... Press Ctrl-C to quit.\n";
  for (;;)
    std::this_thread::sleep_for(std::chrono::seconds(1));
}

static void run_sender(libremidi::API api)
{
  libremidi::observer observer{{.track_any = true}, api};
  const auto ports = observer.get_output_ports();
  if (ports.empty())
  {
    std::cerr << "No output ports available.\n";
    return;
  }

  const auto& port = ports.front();
  std::cerr << "Sending to: " << port.port_name << "\n";

  libremidi::midi_out midi_out{{}, api};
  if (auto err = midi_out.open_port(port); err != stdx::error{})
  {
    std::cerr << "Failed to open output port.\n";
    return;
  }

  // Create the MPE processor in sender mode
  libremidi::mpe_processor mpe{{
      .midi_out = [&](libremidi::message&& msg) { midi_out.send_message(msg); },
      .on_event = [](auto&&) {},
  }};

  // Configure lower zone with 5 member channels (Ch2-6)
  mpe.configure_zone(libremidi::mpe_protocol::zone_type::lower, 5);
  std::cerr << "Configured lower zone: Ch1 (manager), Ch2-6 (members)\n";

  // Play a chord with per-note expression
  struct played_note
  {
    uint8_t channel;
    uint8_t note;
  };

  const uint8_t notes[] = {60, 64, 67}; // C major chord
  played_note active[3];

  // Send note-ons
  for (int i = 0; i < 3; ++i)
  {
    uint8_t ch = mpe.send_note_on(libremidi::mpe_protocol::zone_type::lower, notes[i], 100);
    active[i] = {ch, notes[i]};
    std::cerr << "Note ON: " << (int)notes[i] << " on ch" << (int)ch << "\n";
  }

  // Modulate expression over 2 seconds
  for (int step = 0; step < 40; ++step)
  {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    float t = static_cast<float>(step) / 40.0f;

    for (int i = 0; i < 3; ++i)
    {
      // Per-note pitch bend: slight vibrato, different phase per note
      float phase = t * 6.28f + static_cast<float>(i) * 2.09f;
      auto pb = static_cast<uint16_t>(8192 + static_cast<int>(std::sin(phase) * 2000.0f));
      mpe.send_pitch_bend(active[i].channel, pb);

      // Per-note slide (CC74): sweep from 0 to 127
      auto slide = static_cast<uint8_t>(t * 127.0f);
      mpe.send_timbre(active[i].channel, slide);

      // Per-note pressure: fade in
      auto pressure = static_cast<uint8_t>(t * 100.0f);
      mpe.send_pressure(active[i].channel, pressure);
    }
  }

  // Release all notes
  for (int i = 0; i < 3; ++i)
  {
    mpe.send_note_off(active[i].channel, active[i].note, 64);
    std::cerr << "Note OFF: " << (int)active[i].note << " on ch" << (int)active[i].channel
              << "\n";
  }

  std::cerr << "Done.\n";
}

int main(int argc, char* argv[])
{
#if defined(_WIN32) && __has_include(<winrt/base.h>)
  winrt::init_apartment();
#endif

  auto api = libremidi::midi1::default_api();

  if (argc > 1 && std::string_view(argv[1]) == "send")
    run_sender(api);
  else
    run_receiver(api);

  return 0;
}
