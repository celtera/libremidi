# Device connection / disconnection notification

```cpp
// The callbacks will be called when the relevant event happens.
// Note that they may be called from other threads than the main thread.

libremidi::observer_configuration conf{
    .input_added = [&] (const libremidi::input_port& id) {
      std::cout << "Input connected: " << id.port_name << std::endl;
    },
    .input_removed = [&] (const libremidi::input_port& id) {
      std::cout << "Input removed: " << id.port_name << std::endl;
    },
    .output_added = [&] (const libremidi::output_port& id) {
      std::cout << "Output connected: " << id.port_name << std::endl;
    },
    .output_removed = [&] (const libremidi::output_port& id) {
      std::cout << "Output removed: " << id.port_name << std::endl;
}};

libremidi::observer obs{std::move(conf)};
```

On CoreMIDI, a removal callback receives the port's metadata as observed when
the endpoint was discovered. This also applies to ports already connected when
the observer starts, even if `notify_in_constructor` is false.

With the ALSA sequencer back-ends, `endpoint_added`, `endpoint_updated` and
`endpoint_removed` do the same for UMP endpoints: one per sequencer client, with
its function blocks. A client which does not declare an endpoint gets a block per
port, on the UMP group of the port.
`observer::get_endpoints()` returns the current ones. The other back-ends do not
report endpoints yet.

ALSA gives the number of a closed client to the next one. When this happens
quickly, the new client can be reported as updated, removed, then added.

See `midiobserve.cpp` or `emscripten_midiin.cpp` for an example.
