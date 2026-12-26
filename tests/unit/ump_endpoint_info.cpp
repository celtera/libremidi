#include "../include_catch.hpp"

#include <libremidi/libremidi.hpp>

using namespace libremidi;
using direction = function_block_direction;

namespace
{
function_block_info
block(uint8_t id, direction dir, uint8_t first_group, uint8_t num_groups, bool active = true)
{
  function_block_info fb;
  fb.block_id = id;
  fb.direction = dir;
  fb.groups = {first_group, num_groups};
  fb.active = active;
  return fb;
}
}

TEST_CASE("a group range contains its groups only", "[ump_endpoint_info]")
{
  constexpr group_range r{4, 3};
  CHECK_FALSE(r.contains(3));
  CHECK(r.contains(4));
  CHECK(r.contains(6));
  CHECK_FALSE(r.contains(7));
  CHECK(r.last_group() == 6);
}

TEST_CASE("the direction of a block is the one of the endpoint", "[ump_endpoint_info]")
{
  CHECK(block(0, direction::input, 0, 1).can_receive());
  CHECK_FALSE(block(0, direction::input, 0, 1).can_send());
  CHECK(block(0, direction::output, 0, 1).can_send());
  CHECK_FALSE(block(0, direction::output, 0, 1).can_receive());
  CHECK(block(0, direction::bidirectional, 0, 1).can_send());
  CHECK(block(0, direction::bidirectional, 0, 1).can_receive());
}

TEST_CASE("inactive blocks are only found by identifier", "[ump_endpoint_info]")
{
  ump_endpoint_info ep;
  CHECK_FALSE(ep.has_input());
  CHECK_FALSE(ep.has_output());

  ep.function_blocks
      = {block(0, direction::input, 0, 2), block(1, direction::output, 2, 1, false)};
  CHECK(ep.has_input());
  CHECK_FALSE(ep.has_output());
  CHECK_FALSE(ep.is_bidirectional());
  REQUIRE(ep.find_block(1));
  CHECK(ep.find_block(1)->groups.first_group == 2);
  CHECK(ep.find_block(2) == nullptr);
  REQUIRE(ep.find_block_for_group(1));
  CHECK(ep.find_block_for_group(1)->block_id == 0);
  CHECK(ep.find_block_for_group(2) == nullptr);

  int inputs = 0, outputs = 0;
  ep.input_blocks([&](const function_block_info&) { inputs++; });
  ep.output_blocks([&](const function_block_info&) { outputs++; });
  CHECK(inputs == 1);
  CHECK(outputs == 0);

  ep.function_blocks[1].active = true;
  CHECK(ep.is_bidirectional());
  CHECK(ep.find_block_for_group(2) == &ep.function_blocks[1]);
}

TEST_CASE("the supported protocols of an endpoint", "[ump_endpoint_info]")
{
  ump_endpoint_info ep;
  ep.supported_protocols = midi_protocol::both;
  CHECK(ep.supports_midi1());
  CHECK(ep.supports_midi2());
  ep.supported_protocols = midi_protocol::midi1;
  CHECK(ep.supports_midi1());
  CHECK_FALSE(ep.supports_midi2());
  ep.supported_protocols = midi_protocol::none;
  CHECK_FALSE(ep.supports_midi1());
  CHECK_FALSE(ep.supports_midi2());

  const auto same = ep;
  CHECK(same == ep);
  ep.function_blocks.push_back({});
  CHECK_FALSE(same == ep);
}
