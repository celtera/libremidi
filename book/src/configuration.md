# Advanced configuration

The `midi_in`, `midi_out` and `midi_observer` objects are configured through a `input_configuration` (resp. `output_`, etc.) object passed in argument to the constructor.

Example:

```cpp
#include <libremidi/configurations.hpp>

...

libremidi::midi_in in{
    libremidi::input_configuration{
      .on_message = ...
    , .ignore_sysex = false
    , .ignore_sensing = true
    }
};
```

Note that by default, sysex are ignored and have to be enabled with `ignore_sysex = false` if desired.

## Custom back-end configuration

Additionnally, each back-end supports back-end specific configuration options, to enable users to tap into advanced features of a given API while retaining the general C++ abstraction.

For instance, this enables to set output buffer sizes, chunking parameters, etc. for back-ends which support the feature.


```cpp
#include <libremidi/backends.hpp>

...

libremidi::midi_in in{
    libremidi::input_configuration{
      .on_message = ...
    },
    libremidi::pipewire_input_configuration{
      .client_name = "My app"
    }
};
```

## Network MIDI 2.0 (UDP)

With Boost, the UMP network back-end speaks Network MIDI 2.0: `open_virtual_port` waits for clients on `port`, `open_port` invites the host at `host`:`port`.

```cpp
libremidi::net_ump::dgram_output_configuration conf;
conf.protocol = libremidi::net_ump::protocol::MIDI2_UDP;
conf.host = "192.168.1.20";
conf.port = 5004;
libremidi::midi_out out{{}, conf};
```

A host takes up to 32 clients. A client that finds it full is refused for now, and invites it again every few seconds.

Lost datagrams are recovered from the two repeats that each datagram carries, or asked for again.
The settings are in `libremidi::network_midi2::session_configuration`, for programs that use the session or `midi2_udp_endpoint` directly; the ports of `midi_in` and `midi_out` have the default ones:

- `recovery_wait` (10 ms): how long a missing command is waited for before asking for it. Each further request waits twice as long as the one before, up to 16 times this value.
- `retransmit_attempts` (4): how many times it is asked for without any progress.

With these values, a missing command is asked for after 10, 30, 70 and 150 ms, and given up on after 310 ms: enough for a retry with a round trip of more than 100 ms. What follows the missing command is held back meanwhile, so lower values shorten the longest silence on a bad network, and lose more.
