# MPE

[MIDI Polyphonic Expression](https://midi.org/mpe-midi-polyphonic-expression) gives each note its own pitch bend, timbre and pressure, by playing each note on a channel of its own.

- The channels are grouped in one or two *zones*. The *lower* zone is managed by channel 1 and uses the channels from 2 upwards for the notes, the *upper* zone is managed by channel 16 and uses the channels from 15 downwards.
- Messages on the manager channel apply to the whole zone, those on the other channels to the notes which play there.

`libremidi::mpe_processor`, in `libremidi/protocols/mpe.hpp`, works on MIDI 1 messages in both directions. It does not open ports: it is given the messages which are received, and calls `midi_out` for those to send.

It has no locks: when messages are received and sent from different threads, calls to the same processor have to be protected.

## Receiving

Received messages are turned into events for notes and zones:

```cpp
#include <libremidi/libremidi.hpp>
#include <libremidi/protocols/mpe.hpp>

using mpe = libremidi::mpe_protocol;

libremidi::mpe_processor processor{{
    .midi_out = [](libremidi::message&&) {},
    .on_event = [](const mpe::event_variant& event) {
      if (auto* on = libremidi::get_if<mpe::note_on>(&event))
      { /* on->channel, on->note, on->velocity */ }
      else if (auto* bend = libremidi::get_if<mpe::note_pitch_bend>(&event))
      { /* bend->channel, bend->value: 0 to 16383, 8192 is the center */ }
      else if (auto* off = libremidi::get_if<mpe::note_off>(&event))
      { /* off->channel, off->note, off->velocity */ }
    }}};

libremidi::midi_in midi{{
    .on_message = [&](const libremidi::message& m) { processor.on_midi(m); }}};
```

The events are:

| Notes | Zones |
|---|---|
| `note_on`, `note_off` | `zone_configured` |
| `note_pitch_bend` | `zone_pitch_bend` |
| `note_timbre` (CC 74) | `zone_timbre` |
| `note_pressure` | `zone_pressure` |
| | `zone_control_change`, `zone_program_change` |
| | `pb_sensitivity_changed` |

A note is identified by its channel and its number. If it is played twice on the same channel, there are two `note_on` and two `note_off`. Expression can come before the note which it is for.

**Zones have to be configured.** Notes are ignored until the instrument sends its MPE Configuration Message. If it was sent before the port was open, or is never sent, configure the zone yourself; this also sends the message through `midi_out`:

```cpp
processor.configure_zone(mpe::zone_type::lower, 15);
```

## Sending

Configure a zone, then send notes. The processor chooses the channel of each note, and returns it:

```cpp
libremidi::midi_out midi;

libremidi::mpe_processor processor{{
    .midi_out = [&](libremidi::message&& m) { midi.send_message(m); },
    .on_event = [](const mpe::event_variant&) {}}};

// Channel 1 manages the notes of channels 2 to 6
processor.configure_zone(mpe::zone_type::lower, 5);

const auto channel = processor.send_note_on(mpe::zone_type::lower, 60, 100);
processor.send_pitch_bend(channel, 9000);
processor.send_timbre(channel, 80);
processor.send_pressure(channel, 40);
processor.send_note_off(channel, 60, 64);

// For the whole zone
processor.send_zone_pitch_bend(mpe::zone_type::lower, 8192);
```

A channel keeps the expression of the last note which used it. To choose the one that a note starts with, give it to `send_note_on`; it is sent before the note:

```cpp
processor.send_note_on(
    mpe::zone_type::lower, 64, 100, {.pitch_bend = 8192, .timbre = 64, .pressure = 0});
```

When there are more notes than channels, new notes share the channel with the fewest notes. `send_note_on` returns 0, and sends nothing, when the zone is not configured or the velocity is 0. The functions for a whole zone also send nothing when it is not configured.

When both zones need the same channels, the one configured last takes them, and the other keeps the rest. The notes which played there are stopped.

See `examples/protocols/mpe.cpp` for a complete example.
