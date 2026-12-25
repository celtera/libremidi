# Feature matrix

This table shows which feature is supported by which backend so far, for advanced features.

It may be because the backend does not provide the ability at all (N/A), 
or because it has not been implemented yet.


## Linux & BSD

|               | ALSA Raw | ALSA Seq | PipeWire |
|---------------|----------|----------|----------|
| MIDI 1        | Yes      | Yes      | Yes      |
| MIDI 2        | Yes      | Yes      | N/A      |
| Virtual ports | N/A      | Yes      | Yes      |
| Observer      | Yes      | Yes      | Yes      |
| Scheduling    | No       | No       | No       |


### Special features
- The ALSA Raw back-end allows to perform chunked sending of MIDI messages, 
which can be useful to upload firmwares.

- `libasound` and `libpipewire` are always loaded through `dlopen`.
JACK can also be, optionally.

This allows libremidi to be built on a system with e.g. PipeWire support 
without preventing application loading if the end user does not use it.

## Windows 

|               | WinMM | UWP | WinMIDI |
|---------------|-------|-----|---------|
| MIDI 1        | Yes   | Yes | No      |
| MIDI 2        | N/A   | N/A | Yes     |
| Virtual ports | N/A   | No  | No      |
| Observer      | Yes   | Yes | Yes     |
| Scheduling    | No    | No  | No      |

## Mac & iOS

|               | CoreMIDI |
|---------------|----------|
| MIDI 1        | Yes      |
| MIDI 2        | Yes      |
| Virtual ports | Yes      |
| Observer      | Yes      |
| Scheduling    | No       |

## Web

|               | Emscripten WebMIDI |
|---------------|--------------------|
| MIDI 1        | Yes                |
| MIDI 2        | N/A                |
| Virtual ports | N/A                |
| Observer      | Yes                |
| Scheduling    | No                 |

## Shared backends

|               | JACK |
|---------------|------|
| MIDI 1        | Yes  |
| MIDI 2        | Yes  |
| Virtual ports | Yes  |
| Observer      | Yes  |
| Scheduling    | No   |

### MIDI 2 over JACK
The `JACK_UMP` back-end works with any JACK server: its ports are JACK MIDI ports
that carry the MIDI 2 flag, and Universal MIDI Packets go through them unchanged.

- PipeWire (1.4 and later) knows the flag and converts between such a port and a MIDI 1 client.
  Other programs' ports that were not created through JACK only show the flag with
  `jack.flag-midi2 = true` in PipeWire's `jack.conf`; without it they are seen as MIDI 1 ports.
- The flag (`JackPortIsMIDI2`, `0x20`) was agreed on by the developers of jack2 and PipeWire
  ([jack2#535](https://github.com/jackaudio/jack2/issues/535)), but no release of jack2 has it yet.
- jack2 (as of 1.9.22) and PipeWire before 1.4 do not: the bytes are passed as they are in both
  directions. A MIDI 1 client connected to one of these ports receives UMP bytes that it takes
  for MIDI 1 messages, and MIDI 1 bytes sent to a UMP input come out as meaningless packets.
  UMP clients should only be connected to each other there, and `JACK_UMP` is only used
  when it is asked for by name, never through the automatic selection.
- The packets are 32-bit words in the byte order of the machine, as with PipeWire. Nothing defines this for
  jack2: a program that writes them in big-endian order there does not understand libremidi, nor the reverse.
- libremidi's MIDI 1 JACK observer neither lists nor announces the UMP ports, and the
  `JACK_UMP` observer only knows about them.

### Automatic selection
When no API is asked for, `midi_in`, `midi_out` and `observer` use the first available back-end whose client
opens: for instance PipeWire when the JACK library is installed but no JACK server runs.
`on_error` can be called for one that was tried and did not open, even if a later one works. Some do not
open without calling it.
When none does, the object stays on the first that failed, and its methods return errors.
