#include "../include_catch.hpp"

#include <libremidi/client.hpp>
#include <libremidi/configurations.hpp>

#include <string>

// The dummy back-end refuses every port
TEST_CASE("a client reports a port that does not open, and does not keep it", "[client]")
{
  libremidi::midi1::client client{{.api = libremidi::API::DUMMY}};

  libremidi::input_port in;
  libremidi::output_port out;
  in.api = out.api = libremidi::API::DUMMY;
  CHECK(client.add_input(in, "in") != stdx::error{});
  CHECK(client.add_input(in, "in") != stdx::error{});
  CHECK(client.add_output(out, "out") != stdx::error{});
  CHECK(client.add_output(out, "out") != stdx::error{});
}

TEST_CASE("a client opens each port once, and tells them apart", "[client]")
{
  int written = 0;
  libremidi::shared_configurations backend;
  backend.observer = libremidi::dummy_configuration{};
  backend.in = libremidi::rawio_input_configuration{
      .set_receive_callback = [](auto&&) {}, .stop_receive = [] {}};
  backend.out = libremidi::rawio_output_configuration{.write_bytes = [&](auto) {
    written++;
    return stdx::error{};
  }};
  libremidi::midi1::client client{{.api = libremidi::API::RAW_IO}, backend};

  // Two identical devices, which only differ by their identifier
  libremidi::output_port a, b;
  a.api = b.api = libremidi::API::RAW_IO;
  a.device = std::string{"usb-1"};
  b.device = std::string{"usb-2"};
  a.port_name = b.port_name = "MIDI 1";

  const unsigned char note[]{0x90, 60, 100};
  CHECK(client.add_output(a, "a") == stdx::error{});
  CHECK(client.add_output(a, "a") == stdx::error{});
  CHECK(client.add_output(b, "b") == stdx::error{});
  CHECK(client.send_message(note, 3) == stdx::error{});
  CHECK(written == 2);
  CHECK(client.send_message(b, note, 3) == stdx::error{});
  CHECK(written == 3);
  client.remove_output(a);
  CHECK(client.send_message(note, 3) == stdx::error{});
  CHECK(written == 4);

  libremidi::input_port in;
  in.api = libremidi::API::RAW_IO;
  CHECK(client.add_input(in, "in") == stdx::error{});
}
